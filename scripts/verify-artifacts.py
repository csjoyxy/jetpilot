#!/usr/bin/env python3
# Note on E1 预审 L7 / 复审 L5: 确认已由 382763c 覆盖及环境适配设计，无需额外代码变更。
"""
verify-artifacts.py: Post-package signature, Info.plist, Mach-O target, and entitlements verification for JetPilot.

Verifies:
1. Packaged Payload/JetPilot.app/Info.plist exists, parses cleanly, satisfies hard field assertions,
   matches src/jetpilotd.c JP_VERSION, and matches src/app/Info.plist (with controlled JPGitCommit rules).
2. Mach-O target assertions for both jetpilotd and JetPilot:
   - ARM64 (cputype == 0x0100000C)
   - LC_BUILD_VERSION present with platform == 2 (iOS) and minos == 15.0.0
3. Embedded entitlements extracted via `ldid -e` (or SuperBlob slot 5 fallback):
   - Match source plists (src/entitlements-app.plist and src/entitlements-daemon.plist) exactly
   - Enforce hard security invariants (platform-application == true, no get-task-allow,
     daemon FrontBoard + AssertionD entitlements, app persona-mgmt + application-identifier)
4. Code signature integrity:
   - Validates Mach-O header and LC_CODE_SIGNATURE
   - Validates SuperBlob and CodeDirectory structures
   - Verifies all code page hashes (SHA-256 / SHA-1) against binary pages
   - Verifies special slot hashes (entitlements blob slot -5)
   - Runs `codesign --verify` if codesign tool is present (non-blocking WARN; see F5 note)
5. Diagnostic logging into CI output:
   - CDHash (20-byte candidate and 32-byte full), hash type, embedded entitlements,
     cputype/cpusubtype, binary size & page count, otool -hv / otool -l.
"""

import argparse
import hashlib
import os
import plistlib
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile


EXTRA_SEARCH_PATHS = [
    "/data/home/bin",
    "/data/home/theos/toolchain/linux/iphone/bin",
    "/usr/local/bin",
    "/opt/homebrew/bin",
    "/usr/bin",
]

EXPECTED_CPUTYPE_ARM64 = 0x0100000C
EXPECTED_PLATFORM_IOS = 2
EXPECTED_MINOS = "15.0.0"

PLATFORM_NAMES = {
    1: "macOS",
    2: "iOS",
    3: "tvOS",
    4: "watchOS",
    5: "bridgeOS",
    6: "Mac Catalyst",
    7: "iOS Simulator",
    8: "tvOS Simulator",
    9: "watchOS Simulator",
}


def format_platform(platform_id: int) -> str:
    name = PLATFORM_NAMES.get(platform_id, "Unknown")
    return f"{name} ({platform_id})"


class CorruptTipaError(Exception):
    """tipa 包损坏或不可读（zip 损坏 / 缺 Payload），携带路径与原因的清晰错误。"""


def find_tool(name: str) -> str | None:
    path = shutil.which(name)
    if path:
        return path
    for d in EXTRA_SEARCH_PATHS:
        cand = os.path.join(d, name)
        if os.path.isfile(cand) and os.access(cand, os.X_OK):
            return cand
    return None


def parse_macho(data: bytes, file_path: str):
    if len(data) < 32:
        raise ValueError(f"File too small for Mach-O: {len(data)} bytes ({file_path})")

    magic, cputype, cpusubtype, filetype, ncmds, sizeofcmds, flags, reserved = struct.unpack(
        "<IIIIIIII", data[:32]
    )

    if magic == 0xFEEDFACF:
        is_64 = True
        header_size = 32
    elif magic == 0xFEEDFACE:
        is_64 = False
        header_size = 28
    else:
        raise ValueError(f"Invalid Mach-O magic: 0x{magic:08x} ({file_path})")

    cputype_names = {
        0x0100000C: "ARM64",
        0x01000007: "X86_64",
        0x0000000C: "ARM",
        0x00000007: "I386",
    }
    cputype_str = cputype_names.get(cputype, f"0x{cputype:08x}")
    cpusubtype_str = "ALL" if cpusubtype == 0 else f"0x{cpusubtype:08x}"

    offset = header_size
    cs_offset, cs_size = 0, 0
    build_version = None

    for _ in range(ncmds):
        if offset + 8 > len(data):
            raise ValueError(
                f"Mach-O load command header out of bounds at offset {offset} (size {len(data)}) in {file_path}"
            )
        cmd, cmdsize = struct.unpack("<II", data[offset : offset + 8])
        if cmdsize < 8 or offset + cmdsize > len(data):
            raise ValueError(
                f"Invalid Mach-O load command size {cmdsize} at offset {offset} (size {len(data)}) in {file_path}"
            )
        if cmd == 0x1D:  # LC_CODE_SIGNATURE
            if cmdsize < 16:
                raise ValueError(
                    f"LC_CODE_SIGNATURE cmdsize too small: {cmdsize} (< 16) in {file_path}"
                )
            _, _, cs_offset, cs_size = struct.unpack("<IIII", data[offset : offset + 16])
        elif cmd == 0x32:  # LC_BUILD_VERSION
            if cmdsize < 24:
                raise ValueError(
                    f"LC_BUILD_VERSION cmdsize too small: {cmdsize} (< 24) in {file_path}"
                )
            _, _, platform, minos, sdk, ntools = struct.unpack(
                "<IIIIII", data[offset : offset + 24]
            )
            minos_str = f"{(minos >> 16) & 0xff}.{(minos >> 8) & 0xff}.{minos & 0xff}"
            sdk_str = f"{(sdk >> 16) & 0xff}.{(sdk >> 8) & 0xff}.{sdk & 0xff}"
            build_version = {
                "platform": platform,
                "minos": minos_str,
                "sdk": sdk_str,
                "ntools": ntools,
            }
        offset += cmdsize

    return {
        "magic": magic,
        "is_64": is_64,
        "cputype": cputype,
        "cputype_str": cputype_str,
        "cpusubtype": cpusubtype,
        "cpusubtype_str": cpusubtype_str,
        "ncmds": ncmds,
        "cs_offset": cs_offset,
        "cs_size": cs_size,
        "build_version": build_version,
    }


def verify_code_signature(data: bytes, cs_offset: int, cs_size: int, bin_path: str):
    if not cs_offset or not cs_size:
        raise ValueError(f"Missing LC_CODE_SIGNATURE in {bin_path}")

    if cs_offset + 12 > len(data):
        raise ValueError(f"LC_CODE_SIGNATURE offset out of bounds: {cs_offset}")

    cs_magic, cs_len, count = struct.unpack(">III", data[cs_offset : cs_offset + 12])
    if cs_magic != 0xFADE0CC0:
        raise ValueError(
            f"Invalid SuperBlob magic: 0x{cs_magic:08x} (expected 0xfade0cc0) in {bin_path}"
        )
    if cs_offset + 12 + count * 8 > len(data):
        raise ValueError(f"SuperBlob index table truncated (count={count}) in {bin_path}")

    slots_by_type = {}
    cds_to_verify = []  # list of (slot_type, blob_offset)

    for i in range(count):
        slot_type, slot_off = struct.unpack(
            ">II", data[cs_offset + 12 + i * 8 : cs_offset + 20 + i * 8]
        )
        blob_offset = cs_offset + slot_off
        slots_by_type[slot_type] = blob_offset

        if blob_offset + 8 <= len(data):
            blob_magic, blob_len = struct.unpack(">II", data[blob_offset : blob_offset + 8])
            # CSMAGIC_CODEDIRECTORY is 0xFADE0C02.
            # Slot 0 is primary CD, 0x1000..0x1005 are alternate CDs (CoreTrust bypass / TrollStore)
            if blob_magic == 0xFADE0C02 or slot_type == 0 or (0x1000 <= slot_type <= 0x1005):
                cds_to_verify.append((slot_type, blob_offset))

    if not cds_to_verify:
        raise ValueError(f"No CodeDirectory found in signature ({bin_path})")

    cd_results = []
    all_cds_ok = True

    for slot_type, cd_offset in cds_to_verify:
        if slot_type == 0:
            slot_name = "CSSLOT_CODEDIRECTORY (0x0000, primary)"
        elif 0x1000 <= slot_type <= 0x1005:
            slot_name = f"CSSLOT_ALTERNATE (0x{slot_type:04x}, CoreTrust alternate)"
        else:
            slot_name = f"Slot 0x{slot_type:04x}"

        if cd_offset + 44 > len(data):
            raise ValueError(f"CodeDirectory header truncated at slot 0x{slot_type:04x} in {bin_path}")

        (
            cd_magic,
            cd_len,
            cd_ver,
            cd_flags,
            hash_off,
            ident_off,
            n_special,
            n_code,
            code_limit,
            hash_size,
            hash_type,
            platform,
            page_size_exp,
            spare2,
        ) = struct.unpack(">IIIIIIIIIBBBBI", data[cd_offset : cd_offset + 44])

        if cd_magic != 0xFADE0C02:
            raise ValueError(
                f"Invalid CodeDirectory magic: 0x{cd_magic:08x} at slot 0x{slot_type:04x} in {bin_path}"
            )
        if cd_len < 44 or cd_offset + cd_len > len(data):
            raise ValueError(
                f"CodeDirectory length out of bounds ({cd_len}) at slot 0x{slot_type:04x} in {bin_path}"
            )

        if hash_type == 2:
            hasher_name = "SHA256"
            hasher = hashlib.sha256
        elif hash_type == 1:
            hasher_name = "SHA1"
            hasher = hashlib.sha1
        else:
            raise ValueError(f"Unsupported hash type: {hash_type} at slot 0x{slot_type:04x} in {bin_path}")

        cd_bytes = data[cd_offset : cd_offset + cd_len]
        cdhash_full = hasher(cd_bytes).hexdigest()
        cdhash_20 = cdhash_full[:40]
        page_size = 1 << page_size_exp
        hashes_base = cd_offset + hash_off

        # 1. Verify code page hashes
        code_page_errors = []
        for p in range(n_code):
            page_start = p * page_size
            page_end = min((p + 1) * page_size, code_limit)
            actual_hash = hasher(data[page_start:page_end]).digest()
            expected_hash = data[
                hashes_base + p * hash_size : hashes_base + (p + 1) * hash_size
            ]
            if actual_hash != expected_hash:
                code_page_errors.append(
                    f"Page {p} ({page_start}..{page_end}): expected {expected_hash.hex()}, got {actual_hash.hex()}"
                )

        # 2. Verify all special slots (1..n_special)
        # 复审 L1 & G3: CI 先对裸二进制执行 ldid -S... 再拷入 Info.plist，CodeDirectory 中无
        # slot -1 (Info.plist) / -3 (CodeResources) 哈希，此处跳过外部槽；Info.plist 由
        # verify_info_plist() 独立执行硬断言校验。
        special_slot_errors = []
        special_slots_checked = []
        special_slots_skipped = []
        for s in range(1, n_special + 1):
            expected_ent_hash = data[
                hashes_base - s * hash_size : hashes_base - (s - 1) * hash_size
            ]
            is_zero = (expected_ent_hash == b"\x00" * hash_size)

            if s in slots_by_type:
                s_off = slots_by_type[s]
                if s_off + 8 > len(data):
                    special_slot_errors.append(f"Special slot -{s} header out of bounds")
                    continue
                s_magic, s_len = struct.unpack(">II", data[s_off : s_off + 8])
                if s_len < 8 or s_off + s_len > len(data):
                    special_slot_errors.append(f"Special slot -{s} length out of bounds ({s_len})")
                    continue
                actual_s_hash = hasher(data[s_off : s_off + s_len]).digest()
                if actual_s_hash != expected_ent_hash:
                    special_slot_errors.append(
                        f"Special slot -{s} hash mismatch: expected {expected_ent_hash.hex()}, got {actual_s_hash.hex()}"
                    )
                else:
                    special_slots_checked.append(f"-{s}")
            else:
                if s in (1, 3):
                    special_slots_skipped.append(f"-{s}")
                elif not is_zero:
                    special_slot_errors.append(
                        f"Special slot -{s} expected in CD but missing from SuperBlob"
                    )

        cd_ok = (len(code_page_errors) == 0) and (len(special_slot_errors) == 0)
        if not cd_ok:
            all_cds_ok = False

        cd_info = {
            "slot_type": slot_type,
            "slot_name": slot_name,
            "hash_name": hasher_name,
            "hash_type": hash_type,
            "hash_size": hash_size,
            "page_size": page_size,
            "n_code": n_code,
            "code_limit": code_limit,
            "n_special": n_special,
            "special_checked": special_slots_checked,
            "special_skipped": special_slots_skipped,
            "cdhash_20": cdhash_20,
            "cdhash_full": cdhash_full,
            "code_page_errors": code_page_errors,
            "special_slot_errors": special_slot_errors,
            "ok": cd_ok,
        }
        cd_results.append(cd_info)

        if cd_ok:
            skip_msg = ""
            if special_slots_skipped:
                skip_msg = f", skipped({','.join(special_slots_skipped)}: external)"
            print(
                f"[OK] CodeDirectory {slot_name}: {hasher_name}, all {n_code} code page hashes verified "
                f"(limit {code_limit}B, special slots {special_slots_checked} verified{skip_msg})."
            )
        else:
            print(f"[FAIL] CodeDirectory {slot_name} verification FAILED:")
            for err in code_page_errors:
                print(f"  - Code Page Error: {err}")
            for err in special_slot_errors:
                print(f"  - Special Slot Error: {err}")

    if not all_cds_ok:
        raise ValueError(f"One or more CodeDirectories failed integrity verification in {bin_path}")

    # Primary CD for top-level summary
    primary_cd = cd_results[0]
    return {
        "cdhash_20": primary_cd["cdhash_20"],
        "cdhash_full": primary_cd["cdhash_full"],
        "hash_name": primary_cd["hash_name"],
        "hash_type": primary_cd["hash_type"],
        "hash_size": primary_cd["hash_size"],
        "n_code": primary_cd["n_code"],
        "code_limit": primary_cd["code_limit"],
        "page_size": primary_cd["page_size"],
        "n_special": primary_cd["n_special"],
        "has_ent_slot": 5 in slots_by_type,
        "cds": cd_results,
        "cd_count": len(cd_results),
        "all_cds_ok": all_cds_ok,
    }


def _plist_equal(a, b) -> bool:
    """Exact plist equality that distinguishes bool from int."""
    if type(a) is not type(b):
        return False
    if isinstance(a, dict):
        if a.keys() != b.keys():
            return False
        return all(_plist_equal(a[k], b[k]) for k in a)
    if isinstance(a, list):
        if len(a) != len(b):
            return False
        return all(_plist_equal(x, y) for x, y in zip(a, b))
    return a == b


def compare_entitlements(embedded_dict: dict, expected_dict: dict, name: str) -> list[str]:
    diffs = []
    all_keys = set(embedded_dict.keys()) | set(expected_dict.keys())
    for k in sorted(all_keys):
        if k not in embedded_dict:
            diffs.append(f"Missing key in embedded entitlements: {k}")
        elif k not in expected_dict:
            diffs.append(f"Unexpected extra key in embedded entitlements: {k}")
        elif not _plist_equal(embedded_dict[k], expected_dict[k]):
            diffs.append(
                f"Value mismatch for key '{k}': embedded={embedded_dict[k]!r}, expected={expected_dict[k]!r}"
            )
    return diffs


def extract_jp_version_from_source(jetpilotd_c_path: str) -> str:
    with open(jetpilotd_c_path, "r", encoding="utf-8", errors="replace") as f:
        text = f.read()
    matches = re.findall(r'^[ \t]*#define[ \t]+JP_VERSION[ \t]+"([^"]+)"', text, flags=re.MULTILINE)
    if len(matches) != 1:
        raise ValueError(
            f"Expected exactly 1 JP_VERSION macro definition in {jetpilotd_c_path}, found {len(matches)}"
        )
    return matches[0]


def verify_info_plist(
    app_dir: str,
    expected_info_plist_path: str,
    jetpilotd_c_path: str | None,
) -> tuple[bool, list[str]]:
    print("============================================================")
    print("=== Verifying Packaged Info.plist ===")
    print("============================================================")

    errors: list[str] = []
    pkg_info_path = os.path.join(app_dir, "Info.plist")

    if not os.path.isfile(pkg_info_path):
        err = f"Missing packaged Info.plist at {pkg_info_path}"
        errors.append(err)
        print(f"[FAIL] {err}")
        return False, errors

    try:
        with open(pkg_info_path, "rb") as f:
            pkg_plist = plistlib.load(f)
    except Exception as e:
        err = f"Failed to parse packaged Info.plist: {e}"
        errors.append(err)
        print(f"[FAIL] {err}")
        return False, errors

    if not isinstance(pkg_plist, dict):
        err = f"Packaged Info.plist root is not a dict (got {type(pkg_plist).__name__})"
        errors.append(err)
        print(f"[FAIL] {err}")
        return False, errors

    # 1. Hard assertions on required fields
    if pkg_plist.get("CFBundleIdentifier") != "com.lili.jetpilot":
        errors.append(
            f"CFBundleIdentifier mismatch: got {pkg_plist.get('CFBundleIdentifier')!r}, expected 'com.lili.jetpilot'"
        )
    if pkg_plist.get("CFBundleExecutable") != "JetPilot":
        errors.append(
            f"CFBundleExecutable mismatch: got {pkg_plist.get('CFBundleExecutable')!r}, expected 'JetPilot'"
        )
    if pkg_plist.get("MinimumOSVersion") != "15.0":
        errors.append(
            f"MinimumOSVersion mismatch: got {pkg_plist.get('MinimumOSVersion')!r}, expected '15.0'"
        )

    bundle_ver = pkg_plist.get("CFBundleVersion")
    if not isinstance(bundle_ver, str) or not re.fullmatch(r"[1-9][0-9]*", bundle_ver):
        errors.append(
            f"CFBundleVersion must be a positive integer string (got {bundle_ver!r})"
        )

    short_ver = pkg_plist.get("CFBundleShortVersionString")
    if not isinstance(short_ver, str) or not short_ver:
        errors.append(
            f"CFBundleShortVersionString must be a non-empty string (got {short_ver!r})"
        )
    elif jetpilotd_c_path and os.path.isfile(jetpilotd_c_path):
        try:
            src_jp_ver = extract_jp_version_from_source(jetpilotd_c_path)
            if short_ver != src_jp_ver:
                errors.append(
                    f"CFBundleShortVersionString ({short_ver!r}) != jetpilotd.c JP_VERSION ({src_jp_ver!r})"
                )
        except Exception as e:
            errors.append(f"Failed verifying JP_VERSION against {jetpilotd_c_path}: {e}")

    # 2. Key-by-key comparison against source src/app/Info.plist
    if not expected_info_plist_path or not os.path.isfile(expected_info_plist_path):
        errors.append(f"Expected source Info.plist not found: {expected_info_plist_path}")
    else:
        try:
            with open(expected_info_plist_path, "rb") as f:
                src_plist = plistlib.load(f)
            if not isinstance(src_plist, dict):
                errors.append(f"Source Info.plist root is not a dict: {expected_info_plist_path}")
            else:
                pkg_keys = set(pkg_plist.keys()) - {"JPGitCommit"}
                src_keys = set(src_plist.keys()) - {"JPGitCommit"}
                for k in sorted(pkg_keys | src_keys):
                    if k not in pkg_plist:
                        errors.append(f"Missing key in packaged Info.plist: {k}")
                    elif k not in src_plist:
                        errors.append(f"Unexpected extra key in packaged Info.plist: {k}")
                    elif not _plist_equal(pkg_plist[k], src_plist[k]):
                        errors.append(
                            f"Info.plist value mismatch for '{k}': packaged={pkg_plist[k]!r}, source={src_plist[k]!r}"
                        )

                # JPGitCommit controlled comparison
                src_commit = src_plist.get("JPGitCommit", "")
                pkg_commit = pkg_plist.get("JPGitCommit")
                if not isinstance(pkg_commit, str):
                    errors.append(
                        f"JPGitCommit in packaged Info.plist must be a string (got {pkg_commit!r})"
                    )
                elif isinstance(src_commit, str) and src_commit != "":
                    if pkg_commit != src_commit:
                        errors.append(
                            f"JPGitCommit mismatch: packaged={pkg_commit!r}, source={src_commit!r}"
                        )
                else:
                    if pkg_commit != "" and not re.fullmatch(r"[0-9a-fA-F]{7,40}", pkg_commit):
                        errors.append(
                            f"Invalid JPGitCommit in packaged Info.plist: {pkg_commit!r} (expected empty or 7-40 hex chars)"
                        )
        except Exception as e:
            errors.append(f"Failed reading source Info.plist ({expected_info_plist_path}): {e}")

    if errors:
        for err in errors:
            print(f"[FAIL] Info.plist: {err}")
        print()
        return False, errors

    print(
        f"[OK] Packaged Info.plist verified: {pkg_plist.get('CFBundleIdentifier')} "
        f"v{short_ver} (Build {bundle_ver}), MinimumOSVersion={pkg_plist.get('MinimumOSVersion')}, "
        f"JPGitCommit={pkg_plist.get('JPGitCommit')!r}"
    )
    print()
    return True, []


def extract_app_dir(tipa_path: str, extract_dir: str) -> str:
    try:
        with zipfile.ZipFile(tipa_path, "r") as z:
            z.extractall(extract_dir)
    except (zipfile.BadZipFile, OSError) as e:
        # BadZipFile 处理：损坏/截断的 zip 不再抛 traceback，转为清晰的失败信息
        raise CorruptTipaError(f"cannot extract tipa (corrupt or unreadable zip?): {tipa_path}: {e}") from e
    app_dir = os.path.join(extract_dir, "Payload", "JetPilot.app")
    if not os.path.isdir(app_dir):
        cand = os.path.join(extract_dir, "JetPilot.app")
        if os.path.isdir(cand):
            app_dir = cand
        else:
            raise CorruptTipaError(f"Payload/JetPilot.app not found inside {tipa_path}")
    return app_dir


def write_verification_status(
    status_path: str,
    tipa_path: str,
    is_verified: bool,
    failures: list[str],
    codesign_warnings: list[str],
    cur_results: dict | None,
):
    sha256 = ""
    size = 0
    if os.path.isfile(tipa_path):
        size = os.path.getsize(tipa_path)
        with open(tipa_path, "rb") as f:
            sha256 = hashlib.sha256(f.read()).hexdigest()

    status_str = "VERIFIED" if is_verified else "UNVERIFIED"
    lines = [
        f"STATUS: {status_str}",
        f"TIPA_PATH: {tipa_path}",
        f"TIPA_SIZE: {size}",
        f"TIPA_SHA256: {sha256}",
    ]
    if codesign_warnings:
        lines.append(f"CODESIGN_WARNINGS: {'; '.join(codesign_warnings)}")
    else:
        lines.append("CODESIGN_WARNINGS: NONE")

    if failures:
        lines.append("FAILURES:")
        for fail in failures:
            lines.append(f"  - {fail}")
    else:
        lines.append("FAILURES: NONE")

    if cur_results:
        for bname, binfo in cur_results.items():
            if binfo and binfo.get("sig"):
                cd_count = binfo["sig"].get("cd_count", 0)
                lines.append(f"BINARY_{bname.upper()}_CDS: {cd_count}")

    content = "\n".join(lines) + "\n"
    with open(status_path, "w", encoding="utf-8") as f:
        f.write(content)


def verify_binary(
    bin_path: str,
    expected_plist_path: str,
    is_daemon: bool,
) -> tuple[bool, dict]:
    bin_name = os.path.basename(bin_path)
    print("============================================================")
    print(f"=== Verifying Binary: {bin_name} ===")
    print("============================================================")

    errors = []
    info = {
        "bin_name": bin_name,
        "bin_path": bin_path,
        "size": 0,
        "cputype": "Unknown",
        "cpusubtype": "Unknown",
        "platform": "N/A",
        "minos": "N/A",
        "sdk": "N/A",
        "sig": None,
        "ent_ok": False,
        "frontboard_ok": None,
        "sig_ok": False,
        "codesign_verdict": "SKIPPED",
        "overall_ok": False,
        "errors": errors,
    }

    if not os.path.isfile(bin_path):
        err = f"Binary not found at: {bin_path}"
        errors.append(err)
        print(f"[FAIL] {err}")
        return False, info
    if not os.path.isfile(expected_plist_path):
        err = f"Expected entitlements file not found: {expected_plist_path}"
        errors.append(err)
        print(f"[FAIL] {err}")
        return False, info

    with open(bin_path, "rb") as f:
        data = f.read()
    info["size"] = len(data)

    # 1. Mach-O Structure & Target Assertions (G4)
    try:
        macho = parse_macho(data, bin_path)
        info["cputype"] = macho["cputype_str"]
        info["cpusubtype"] = macho["cpusubtype_str"]
        if macho.get("build_version"):
            bv = macho["build_version"]
            info["platform"] = format_platform(bv["platform"])
            info["minos"] = bv.get("minos", "N/A")
            info["sdk"] = bv.get("sdk", "N/A")
    except Exception as e:
        err = f"Failed parsing Mach-O structure: {e}"
        errors.append(err)
        print(f"[FAIL] {err}")
        return False, info

    macho_errors = []
    if macho["cputype"] != EXPECTED_CPUTYPE_ARM64:
        macho_errors.append(
            f"Unexpected Mach-O cputype: {macho['cputype_str']} (0x{macho['cputype']:08x}), expected ARM64 (0x{EXPECTED_CPUTYPE_ARM64:08x})"
        )
    bv = macho.get("build_version")
    if bv is None:
        macho_errors.append("Missing LC_BUILD_VERSION load command")
    else:
        if bv["platform"] != EXPECTED_PLATFORM_IOS:
            macho_errors.append(
                f"Unexpected LC_BUILD_VERSION platform: {format_platform(bv['platform'])}, expected {format_platform(EXPECTED_PLATFORM_IOS)}"
            )
        if bv["minos"] != EXPECTED_MINOS:
            macho_errors.append(
                f"Unexpected LC_BUILD_VERSION minos: {bv['minos']!r}, expected {EXPECTED_MINOS!r}"
            )

    if macho_errors:
        errors.extend(macho_errors)
        for err in macho_errors:
            print(f"[FAIL] {err}")
        return False, info
    print(
        f"[OK] Mach-O target verified: {macho['cputype_str']}, "
        f"platform={format_platform(bv['platform'])}, minos={bv['minos']} (sdk {bv['sdk']})"
    )

    # 2. Extract Embedded Entitlements via ldid -e or fallback to Mach-O SuperBlob slot 5
    ldid_bin = find_tool("ldid")
    embedded_raw = None
    embedded_ent = None
    if ldid_bin:
        try:
            proc = subprocess.run([ldid_bin, "-e", bin_path], capture_output=True, check=True)
            embedded_raw = proc.stdout
            embedded_ent = plistlib.loads(embedded_raw)
        except Exception as e:
            print(f"[WARN] ldid -e failed: {e}; falling back to direct extraction")

    if embedded_ent is None and macho.get("cs_offset"):
        try:
            cs_offset = macho["cs_offset"]
            if cs_offset + 12 <= len(data):
                cs_magic, cs_len, count = struct.unpack(">III", data[cs_offset : cs_offset + 12])
                if cs_magic == 0xFADE0CC0:
                    if cs_offset + 12 + count * 8 > len(data):
                        raise ValueError(f"SuperBlob index table truncated (count={count})")
                    for i in range(count):
                        slot_type, slot_off = struct.unpack(
                            ">II", data[cs_offset + 12 + i * 8 : cs_offset + 20 + i * 8]
                        )
                        if slot_type == 5:
                            e_off = cs_offset + slot_off
                            if e_off + 8 > len(data):
                                raise ValueError(f"CSSLOT_ENTITLEMENTS header out of bounds at {e_off}")
                            emagic, elen = struct.unpack(">II", data[e_off : e_off + 8])
                            if elen < 8 or e_off + elen > len(data):
                                raise ValueError(
                                    f"CSSLOT_ENTITLEMENTS length out of bounds: {elen} at {e_off} (size {len(data)})"
                                )
                            embedded_raw = data[e_off + 8 : e_off + elen]
                            embedded_ent = plistlib.loads(embedded_raw)
                            break
        except Exception as e:
            err = f"Direct entitlements extraction failed: {e}"
            errors.append(err)
            print(f"[FAIL] {err}")
            return False, info

    if not isinstance(embedded_ent, dict):
        err = "Could not extract embedded entitlements dict (ldid missing and no valid CSSLOT_ENTITLEMENTS)"
        errors.append(err)
        print(f"[FAIL] {err}")
        return False, info

    # 3. Compare with Expected Entitlements + Hard Security Invariants (G4)
    info["ent_source"] = os.path.basename(expected_plist_path)
    try:
        with open(expected_plist_path, "rb") as f:
            expected_ent = plistlib.load(f)
    except Exception as e:
        err = f"Failed reading expected plist {expected_plist_path}: {e}"
        errors.append(err)
        print(f"[FAIL] {err}")
        return False, info

    ent_errors = []
    diffs = compare_entitlements(embedded_ent, expected_ent, bin_name)
    if diffs:
        ent_errors.extend(diffs)
        print(f"[FAIL] Embedded entitlements mismatch against {os.path.basename(expected_plist_path)}:")
        for d in diffs:
            print(f"  - {d}")

    # Hard security invariants independent of source plist (prevents tampered source plist bypass)
    invariant_errors = []
    if embedded_ent.get("platform-application") is not True:
        invariant_errors.append(
            f"Missing required entitlement: platform-application must be true (got {embedded_ent.get('platform-application')!r})"
        )
    if "get-task-allow" in embedded_ent:
        invariant_errors.append(
            f"Forbidden entitlement present: get-task-allow={embedded_ent.get('get-task-allow')!r}"
        )

    if is_daemon:
        fb_key = "com.apple.frontboard.launchapplications"
        fb_val = (embedded_ent.get(fb_key) is True)
        info["frontboard_ok"] = fb_val
        if not fb_val:
            invariant_errors.append(f"Daemon missing required entitlement: {fb_key} == true")
        asm_key = "com.apple.assertiond.app-state-monitor"
        if embedded_ent.get(asm_key) is not True:
            invariant_errors.append(f"Daemon missing required entitlement: {asm_key} == true")
    else:
        pm_key = "com.apple.private.persona-mgmt"
        if embedded_ent.get(pm_key) is not True:
            invariant_errors.append(f"App missing required entitlement: {pm_key} == true")
        if embedded_ent.get("application-identifier") != "com.lili.jetpilot":
            invariant_errors.append(
                f"App application-identifier mismatch: got {embedded_ent.get('application-identifier')!r}, expected 'com.lili.jetpilot'"
            )

    if invariant_errors:
        ent_errors.extend(invariant_errors)
        for err in invariant_errors:
            print(f"[FAIL] Entitlement security invariant: {err}")

    if ent_errors:
        errors.extend(ent_errors)
        return False, info

    info["ent_ok"] = True
    print(f"[OK] Embedded entitlements match {os.path.basename(expected_plist_path)} and pass hard security invariants.")

    # 4. Code Signature & Page Hashes
    try:
        sig = verify_code_signature(data, macho["cs_offset"], macho["cs_size"], bin_path)
        info["sig"] = sig
        info["sig_ok"] = True
        print(
            f"[OK] Signature integrity: {sig['cd_count']} CodeDirectory structure(s) verified."
        )
    except Exception as e:
        err = f"Code signature verification failed: {e}"
        errors.append(err)
        print(f"[FAIL] {err}")
        return False, info

    # 5. External codesign --verify (if available) - F5: intentionally kept as NON-BLOCKING WARN
    # CI ad-hoc/pseudo-signs TrollStore binaries with `ldid`, whose codesign --verify behavior
    # on macOS CI needs live observation before deciding whether to tighten into hard FAIL.
    codesign_bin = find_tool("codesign")
    if codesign_bin:
        r_cs = subprocess.run(
            [codesign_bin, "--verify", "--verbose=2", bin_path],
            capture_output=True,
            text=True,
        )
        if r_cs.returncode != 0:
            cs_out = (r_cs.stderr or r_cs.stdout or "").strip()
            first_line = cs_out.splitlines()[0] if cs_out else f"exit code {r_cs.returncode}"
            info["codesign_verdict"] = f"WARN: {first_line}"
            print(f"[WARN] codesign --verify reported failure (non-blocking):\n{cs_out}")
        else:
            info["codesign_verdict"] = "PASSED"
            print("[OK] codesign --verify verification passed.")
    else:
        info["codesign_verdict"] = "SKIPPED (no codesign)"
        print("[INFO] codesign tool not found on this system; page hashes verified directly.")

    # 6. Detailed Diagnostics to CI Log
    print("--- Diagnostic Information ---")
    print(f"File Path:        {bin_path}")
    print(f"File Size:        {len(data)} bytes")
    print(f"Page Count:       {sig['n_code']} pages (page size {sig['page_size']} bytes, code limit {sig['code_limit']})")
    print(f"CPU Type/Subtype: {macho['cputype_str']} / {macho['cpusubtype_str']}")
    print(f"Hash Type:        {sig['hash_name']} (type={sig['hash_type']}, size={sig['hash_size']} bytes)")
    print(f"Candidate CDHash: {sig['cdhash_20']}")
    print(f"Full CDHash:      {sig['cdhash_full']}")
    print("Embedded Entitlements (ldid -e):")
    if embedded_raw:
        print(embedded_raw.decode("utf-8", errors="replace").strip())

    otool_bin = find_tool("otool")
    if otool_bin:
        r_hv = subprocess.run([otool_bin, "-hv", bin_path], capture_output=True, text=True)
        print("otool -hv (Mach Header):")
        print(r_hv.stdout.strip())

        r_l = subprocess.run([otool_bin, "-l", bin_path], capture_output=True, text=True)
        lines = r_l.stdout.splitlines()
        found_lc = False
        for i, line in enumerate(lines):
            if "LC_BUILD_VERSION" in line:
                start_idx = max(0, i - 1) if lines[max(0, i - 1)].startswith("Load command") else i
                print("otool -l (LC_BUILD_VERSION):")
                print("\n".join(lines[start_idx : start_idx + 9]))
                found_lc = True
                break
        if not found_lc and macho["build_version"]:
            bv = macho["build_version"]
            print(
                f"LC_BUILD_VERSION (parsed): minos={bv['minos']}, sdk={bv['sdk']}, platform={format_platform(bv['platform'])}"
            )
    elif macho["build_version"]:
        bv = macho["build_version"]
        print(
            f"LC_BUILD_VERSION (parsed): minos={bv['minos']}, sdk={bv['sdk']}, platform={format_platform(bv['platform'])}"
        )

    print()

    info["overall_ok"] = True
    return True, info


def verify_tipa_package(
    tipa_path: str,
    app_plist: str,
    daemon_plist: str,
    info_plist: str,
    jetpilotd_c: str | None,
) -> tuple[bool, dict, list[str], list[str]]:
    print("============================================================")
    print(f"=== Verifying Package: {tipa_path} ===")
    print("============================================================")
    temp_dir = tempfile.mkdtemp(prefix="jp_pkg_")
    results = {}
    failures = []
    codesign_warnings = []
    try:
        try:
            app_dir = extract_app_dir(tipa_path, temp_dir)
        except CorruptTipaError as e:
            # BadZipFile / 缺 Payload：打印清晰的一行错误，直接判 UNVERIFIED (exit 2)，无 traceback
            print(f"[FAIL] {e}")
            failures.append(str(e))
            results["jetpilotd"] = {}
            results["JetPilot"] = {}
            return False, results, failures, codesign_warnings

        info_ok, info_errors = verify_info_plist(app_dir, info_plist, jetpilotd_c)
        if not info_ok:
            for err in info_errors:
                failures.append(f"Info.plist: {err}")

        daemon_bin = os.path.join(app_dir, "jetpilotd")
        app_bin = os.path.join(app_dir, "JetPilot")

        daemon_ok, daemon_info = verify_binary(
            daemon_bin, daemon_plist, is_daemon=True
        )
        app_ok, app_info = verify_binary(
            app_bin, app_plist, is_daemon=False
        )
        results["jetpilotd"] = daemon_info
        results["JetPilot"] = app_info

        if not daemon_ok:
            for err in daemon_info.get("errors", ["daemon verification failed"]):
                failures.append(f"jetpilotd: {err}")
        if not app_ok:
            for err in app_info.get("errors", ["app verification failed"]):
                failures.append(f"JetPilot: {err}")

        if daemon_info.get("codesign_verdict", "").startswith("WARN:"):
            codesign_warnings.append(f"jetpilotd: {daemon_info['codesign_verdict']}")
        if app_info.get("codesign_verdict", "").startswith("WARN:"):
            codesign_warnings.append(f"JetPilot: {app_info['codesign_verdict']}")

        pkg_ok = info_ok and daemon_ok and app_ok
        return pkg_ok, results, failures, codesign_warnings
    finally:
        shutil.rmtree(temp_dir, ignore_errors=True)


def main():
    parser = argparse.ArgumentParser(
        description="Verify Info.plist, Mach-O target, signatures, page hashes, and entitlements of JetPilot package."
    )
    parser.add_argument(
        "tipa_pos",
        nargs="?",
        default=None,
        help="Path to JetPilot.tipa (positional)",
    )
    parser.add_argument(
        "--tipa",
        dest="tipa_opt",
        default=None,
        help="Path to JetPilot.tipa (named option)",
    )
    parser.add_argument(
        "--app-plist",
        default=None,
        help="Path to entitlements-app.plist",
    )
    parser.add_argument(
        "--daemon-plist",
        default=None,
        help="Path to entitlements-daemon.plist",
    )
    parser.add_argument(
        "--info-plist",
        default=None,
        help="Path to source Info.plist (default: <repo_root>/src/app/Info.plist)",
    )
    parser.add_argument(
        "--status-file",
        default=None,
        help="Path to write verification status file (default: <tipa_path>.verification)",
    )
    args = parser.parse_args()

    repo_root = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
    tipa_path = args.tipa_opt or args.tipa_pos or os.path.join(repo_root, "src", "JetPilot.tipa")
    app_plist = args.app_plist or os.path.join(repo_root, "src", "entitlements-app.plist")
    daemon_plist = args.daemon_plist or os.path.join(repo_root, "src", "entitlements-daemon.plist")
    info_plist = args.info_plist or os.path.join(repo_root, "src", "app", "Info.plist")
    jetpilotd_c = os.path.join(repo_root, "src", "jetpilotd.c")

    if not os.path.isfile(tipa_path):
        print(f"[FAIL] tipa file not found: {tipa_path}")
        sys.exit(1)

    cur_ok, cur_results, failures, codesign_warnings = verify_tipa_package(
        tipa_path, app_plist, daemon_plist, info_plist, jetpilotd_c
    )

    # Write verification status file
    status_file = args.status_file or (tipa_path + ".verification")
    write_verification_status(
        status_file,
        tipa_path,
        cur_ok,
        failures,
        codesign_warnings,
        cur_results,
    )
    print(f"[INFO] Verification status written to: {status_file}")

    # Set GitHub Actions output if available
    gh_output = os.environ.get("GITHUB_OUTPUT")
    if gh_output:
        try:
            with open(gh_output, "a", encoding="utf-8") as f:
                f.write(f"package_status={'VERIFIED' if cur_ok else 'UNVERIFIED'}\n")
                f.write(f"is_verified={'true' if cur_ok else 'false'}\n")
        except Exception:
            pass

    if not cur_ok:
        print("============================================================")
        print("[FAIL] Package verification FAILED (package marked as UNVERIFIED).")
        print("============================================================")
        sys.exit(2)

    print("============================================================")
    print("[SUCCESS] All package Info.plist, Mach-O target, signatures, and entitlements PASSED.")
    print("============================================================")
    sys.exit(0)


if __name__ == "__main__":
    main()
