#ifndef JP_JB_LAUNCHD_H
#define JP_JB_LAUNCHD_H

/*
 * jp_jb_launchd.h — 纯 C POSIX 越狱 LaunchDaemon 伴侣核心库
 *
 * 零 UIKit/Foundation 依赖，纯 POSIX fd I/O，所有辅助函数均为 static inline，
 * 供 src/jetpilotd.c、src/app/JPLaunchDaemonManager.m 与 Linux 单测直接复用。
 */

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define JP_JB_PLIST_LABEL       "com.lili.jetpilotd"
#define JP_JB_PLIST_FILENAME    "com.lili.jetpilotd.plist"
#define JP_JB_LAUNCHD_SUBDIR    "Library/LaunchDaemons"
#define JP_JB_LAUNCHD_ARG       "--launchd"
#define JP_JB_DEFAULT_APPS_ROOT "/var/containers/Bundle/Application"
#define JP_JB_LEGACY_ROOTLESS   "/var/jb"
#define JP_JB_THROTTLE_SEC      5
#define JP_JB_EXIT_TIMEOUT_SEC  10
#define JP_JB_PLIST_MAX_BYTES   16384

typedef enum {
    JP_JB_PLIST_NOT_INSTALLED = 0,
    JP_JB_PLIST_SYNCED        = 1,
    JP_JB_PLIST_STALE_PATH    = 2,
    JP_JB_PLIST_CORRUPT       = 3,
} jp_jb_plist_state_t;

typedef struct {
    int  found;                 /* 1 = 找到有效 jbroot 布局（盘上存在，不代表越狱已激活） */
    int  is_roothide;           /* 1 = .jbroot-*；0 = /var/jb 兼容回落 */
    char jbroot[1024];          /* 规范化 jbroot 目录路径，无尾斜杠 */
    char launchctl_path[1280];  /* 可执行 launchctl 绝对路径 */
    char launchctl_rel[64];     /* 相对路径：usr/bin/launchctl | bin/launchctl | basebin/launchctl */
    char plist_path[1280];      /* <jbroot>/Library/LaunchDaemons/com.lili.jetpilotd.plist */
} jp_jb_layout_t;

static inline int jp_jb_str_is_safe_xml_path(const char *s) {
    if (!s || s[0] != '/') return 0;
    size_t len = strlen(s);
    if (len < 1 || len > 1023) return 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20 || c == 0x7f) return 0;
        if (c == '<' || c == '>' || c == '&' || c == '"' || c == '\'') return 0;
        if (c == '/' && i + 2 < len && s[i + 1] == '.' && s[i + 2] == '.') {
            if (i + 3 == len || s[i + 3] == '/') return 0;
        }
    }
    return 1;
}

static inline const char *jp_jb_strip_private_var(const char *p) {
    if (!p) return "";
    if (strncmp(p, "/private/var/", 13) == 0) {
        return p + 8;
    }
    return p;
}

static inline int jp_jb_valid_jbroot_basename(const char *name) {
    static const char prefix[] = ".jbroot-";
    const size_t plen = sizeof(prefix) - 1;
    if (!name || strncmp(name, prefix, plen) != 0) return 0;
    const char *suf = name + plen;
    size_t slen = strlen(suf);
    if (slen < 1 || slen > 64) return 0;
    for (size_t i = 0; i < slen; i++) {
        unsigned char c = (unsigned char)suf[i];
        int ok = (c >= '0' && c <= '9') ||
                 (c >= 'A' && c <= 'Z') ||
                 (c >= 'a' && c <= 'z') ||
                 c == '_' || c == '-';
        if (!ok) return 0;
    }
    return 1;
}

static inline int jp_jb_validate_daemon_path_ex(const char *daemon_path, const char *allowed_prefix) {
    if (!jp_jb_str_is_safe_xml_path(daemon_path)) return -1;
    if (allowed_prefix != NULL) {
        size_t plen = strlen(allowed_prefix);
        if (plen == 0) return -1;
        if (strncmp(daemon_path, allowed_prefix, plen) != 0) return -1;
        if (allowed_prefix[plen - 1] != '/' && daemon_path[plen] != '/') return -1;
        return 0;
    }
    static const char kAppsPrefix[] = "/var/containers/Bundle/Application/";
    static const char kBinSuffix[]  = "/JetPilot.app/jetpilotd";
    const size_t pre_len = sizeof(kAppsPrefix) - 1;
    const size_t suf_len = sizeof(kBinSuffix) - 1;
    const char *norm = jp_jb_strip_private_var(daemon_path);
    size_t nlen = strlen(norm);
    if (nlen <= pre_len + suf_len) return -1;
    if (strncmp(norm, kAppsPrefix, pre_len) != 0) return -1;
    if (strcmp(norm + nlen - suf_len, kBinSuffix) != 0) return -1;
    return 0;
}

static inline int jp_jb_join2(char *dst, size_t dst_sz, const char *a, const char *b) {
    if (!dst || dst_sz == 0 || !a || !b) return -1;
    size_t alen = strlen(a);
    size_t blen = strlen(b);
    while (alen > 1 && a[alen - 1] == '/') alen--;
    while (blen > 0 && b[0] == '/') { b++; blen--; }
    int need_slash = (alen > 0 && a[alen - 1] != '/') ? 1 : 0;
    if (alen + (size_t)need_slash + blen + 1 > dst_sz) return -1;
    memcpy(dst, a, alen);
    size_t pos = alen;
    if (need_slash) dst[pos++] = '/';
    memcpy(dst + pos, b, blen);
    dst[pos + blen] = '\0';
    return 0;
}

static inline int jp_jb_is_allowed_legacy_root_path(const char *resolved) {
    if (!resolved || resolved[0] != '/') return 0;
    if (strncmp(resolved, "/var/mobile/", 12) == 0 || strcmp(resolved, "/var/mobile") == 0) return 0;
    if (strncmp(resolved, "/private/var/mobile/", 20) == 0 || strcmp(resolved, "/private/var/mobile") == 0) return 0;
    if (strncmp(resolved, "/tmp/", 5) == 0 || strcmp(resolved, "/tmp") == 0) return 0;
    if (strncmp(resolved, "/private/tmp/", 13) == 0 || strcmp(resolved, "/private/tmp") == 0) return 0;
    if (strncmp(resolved, "/private/preboot/", 17) == 0) return 1;
    if (strncmp(resolved, "/var/", 5) == 0) return 1;
    if (strncmp(resolved, "/private/var/", 13) == 0) return 1;
    return 0;
}

static inline int jp_jb_find_launchctl_in_root(const char *jbroot,
                                               char *out_path, size_t out_sz,
                                               char *out_rel, size_t rel_sz) {
    static const char *const kRelCandidates[3] = {
        "usr/bin/launchctl",
        "bin/launchctl",
        "basebin/launchctl"
    };
    if (!jbroot || !jp_jb_str_is_safe_xml_path(jbroot)) return -1;

    char root_real[PATH_MAX];
    int has_root_real = (realpath(jbroot, root_real) != NULL);
    size_t root_real_len = has_root_real ? strlen(root_real) : 0;

    for (size_t i = 0; i < 3; i++) {
        char cand[1280];
        if (jp_jb_join2(cand, sizeof(cand), jbroot, kRelCandidates[i]) != 0) continue;
        if (!jp_jb_str_is_safe_xml_path(cand)) continue;
        struct stat lst;
        if (lstat(cand, &lst) != 0) continue;
        if (S_ISLNK(lst.st_mode)) {
            char cand_real[PATH_MAX];
            if (!has_root_real || realpath(cand, cand_real) == NULL) continue;
            if (strncmp(cand_real, root_real, root_real_len) != 0) continue;
            if (cand_real[root_real_len] != '/' && cand_real[root_real_len] != '\0') continue;
        }
        struct stat st;
        if (stat(cand, &st) != 0) continue;
        if (!S_ISREG(st.st_mode)) continue;
        if (access(cand, X_OK) != 0) continue;

        if (out_path && out_sz > 0) {
            size_t clen = strlen(cand);
            if (clen + 1 > out_sz) return -1;
            memcpy(out_path, cand, clen + 1);
        }
        if (out_rel && rel_sz > 0) {
            size_t rlen = strlen(kRelCandidates[i]);
            if (rlen + 1 > rel_sz) return -1;
            memcpy(out_rel, kRelCandidates[i], rlen + 1);
        }
        return 0;
    }
    return -1;
}

static inline int jp_jb_discover_layout_ex(const char *apps_root,
                                           const char *legacy_rootless,
                                           jp_jb_layout_t *out) {
    if (!out) return -1;
    memset(out, 0, sizeof(*out));

    const char *root_src = (apps_root && apps_root[0]) ? apps_root : JP_JB_DEFAULT_APPS_ROOT;
    char root_clean[1024];
    size_t rlen = strlen(root_src);
    while (rlen > 1 && root_src[rlen - 1] == '/') rlen--;
    if (rlen == 0 || rlen >= sizeof(root_clean)) return -1;
    memcpy(root_clean, root_src, rlen);
    root_clean[rlen] = '\0';

    DIR *dir = opendir(root_clean);
    if (dir) {
        int have_best = 0;
        int best_score = -1;
        time_t best_mtime = 0;
        char best_name[128];
        best_name[0] = '\0';
        jp_jb_layout_t best_layout;
        memset(&best_layout, 0, sizeof(best_layout));

        struct dirent *ent = NULL;
        while ((ent = readdir(dir)) != NULL) {
            if (!jp_jb_valid_jbroot_basename(ent->d_name)) continue;

            char cand[1024];
            if (jp_jb_join2(cand, sizeof(cand), root_clean, ent->d_name) != 0) continue;

            struct stat st_jb;
            if (lstat(cand, &st_jb) != 0) continue;
            if (!S_ISDIR(st_jb.st_mode) || S_ISLNK(st_jb.st_mode)) continue;

            char ld_dir[1280];
            if (jp_jb_join2(ld_dir, sizeof(ld_dir), cand, JP_JB_LAUNCHD_SUBDIR) != 0) continue;
            struct stat st_ld;
            if (lstat(ld_dir, &st_ld) != 0) continue;
            if (!S_ISDIR(st_ld.st_mode) || S_ISLNK(st_ld.st_mode)) continue;

            char lc_path[1280];
            char lc_rel[64];
            if (jp_jb_find_launchctl_in_root(cand, lc_path, sizeof(lc_path), lc_rel, sizeof(lc_rel)) != 0) {
                continue;
            }

            char pl_path[1280];
            if (jp_jb_join2(pl_path, sizeof(pl_path), ld_dir, JP_JB_PLIST_FILENAME) != 0) continue;

            int score = 0;
            char probe[1280];
            struct stat st_p;
            if (jp_jb_join2(probe, sizeof(probe), cand, ".installed_dopamine") == 0 &&
                lstat(probe, &st_p) == 0) {
                score += 4;
            }
            if ((jp_jb_join2(probe, sizeof(probe), cand, "basebin/jailbreakd") == 0 &&
                 lstat(probe, &st_p) == 0) ||
                (jp_jb_join2(probe, sizeof(probe), cand, "basebin/launchdhook.dylib") == 0 &&
                 lstat(probe, &st_p) == 0)) {
                score += 2;
            }
            if (lstat(pl_path, &st_p) == 0) {
                score += 1;
            }

            int better = 0;
            if (!have_best) {
                better = 1;
            } else if (score > best_score) {
                better = 1;
            } else if (score == best_score) {
                if (st_jb.st_mtime > best_mtime) {
                    better = 1;
                } else if (st_jb.st_mtime == best_mtime && strcmp(ent->d_name, best_name) > 0) {
                    better = 1;
                }
            }

            if (better) {
                have_best = 1;
                best_score = score;
                best_mtime = st_jb.st_mtime;
                size_t nlen = strlen(ent->d_name);
                if (nlen >= sizeof(best_name)) nlen = sizeof(best_name) - 1;
                memcpy(best_name, ent->d_name, nlen);
                best_name[nlen] = '\0';

                memset(&best_layout, 0, sizeof(best_layout));
                best_layout.found = 1;
                best_layout.is_roothide = 1;
                memcpy(best_layout.jbroot, cand, strlen(cand) + 1);
                memcpy(best_layout.launchctl_path, lc_path, strlen(lc_path) + 1);
                memcpy(best_layout.launchctl_rel, lc_rel, strlen(lc_rel) + 1);
                memcpy(best_layout.plist_path, pl_path, strlen(pl_path) + 1);
            }
        }
        closedir(dir);

        if (have_best) {
            *out = best_layout;
            return 0;
        }
    }

    if (legacy_rootless && legacy_rootless[0]) {
        char resolved[PATH_MAX];
        if (realpath(legacy_rootless, resolved) != NULL) {
            size_t len = strlen(resolved);
            while (len > 1 && resolved[len - 1] == '/') {
                resolved[--len] = '\0';
            }
            int is_prod_legacy = (strcmp(legacy_rootless, JP_JB_LEGACY_ROOTLESS) == 0);
            if (len > 0 && len < sizeof(out->jbroot) &&
                (!is_prod_legacy || jp_jb_is_allowed_legacy_root_path(resolved))) {
                struct stat st_r;
                char ld_dir[1280];
                struct stat st_ld;
                char lc_path[1280];
                char lc_rel[64];
                char pl_path[1280];
                if (lstat(resolved, &st_r) == 0 && S_ISDIR(st_r.st_mode) && !S_ISLNK(st_r.st_mode) &&
                    jp_jb_join2(ld_dir, sizeof(ld_dir), resolved, JP_JB_LAUNCHD_SUBDIR) == 0 &&
                    lstat(ld_dir, &st_ld) == 0 && S_ISDIR(st_ld.st_mode) && !S_ISLNK(st_ld.st_mode) &&
                    jp_jb_find_launchctl_in_root(resolved, lc_path, sizeof(lc_path), lc_rel, sizeof(lc_rel)) == 0 &&
                    jp_jb_join2(pl_path, sizeof(pl_path), ld_dir, JP_JB_PLIST_FILENAME) == 0) {
                    out->found = 1;
                    out->is_roothide = 0;
                    memcpy(out->jbroot, resolved, len + 1);
                    memcpy(out->launchctl_path, lc_path, strlen(lc_path) + 1);
                    memcpy(out->launchctl_rel, lc_rel, strlen(lc_rel) + 1);
                    memcpy(out->plist_path, pl_path, strlen(pl_path) + 1);
                    return 0;
                }
            }
        }
    }

    return -1;
}

static inline int jp_jb_discover_layout(jp_jb_layout_t *out) {
    return jp_jb_discover_layout_ex(NULL, JP_JB_LEGACY_ROOTLESS, out);
}

static inline const char *jp_jb_skip_ws(const char *p) {
    while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) {
        p++;
    }
    return p;
}

static inline void jp_jb_extract_prog0_fallback(const char *xml, size_t xml_len,
                                                char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    out[0] = '\0';
    if (!xml || xml_len == 0 || xml_len > JP_JB_PLIST_MAX_BYTES) return;
    char *buf = (char *)malloc(xml_len + 1);
    if (!buf) return;
    memcpy(buf, xml, xml_len);
    buf[xml_len] = '\0';
    const char *pa = strstr(buf, "<key>ProgramArguments</key>");
    const char *arr = pa ? strstr(pa, "<array>") : NULL;
    const char *s1 = arr ? strstr(arr, "<string>") : NULL;
    const char *e1 = s1 ? strstr(s1 + 8, "</string>") : NULL;
    if (s1 && e1 && e1 > s1 + 8) {
        size_t len = (size_t)(e1 - (s1 + 8));
        if (len >= out_sz) len = out_sz - 1;
        memcpy(out, s1 + 8, len);
        out[len] = '\0';
    }
    free(buf);
}

static inline int jp_jb_validate_plist_xml(const char *xml, size_t xml_len,
                                           char *prog0_out, size_t prog0_sz) {
    if (prog0_out && prog0_sz > 0) prog0_out[0] = '\0';
    if (!xml || xml_len == 0 || xml_len > JP_JB_PLIST_MAX_BYTES) return -1;
    if (memchr(xml, '\0', xml_len) != NULL) return -1;

    char *buf = (char *)malloc(xml_len + 1);
    if (!buf) return -1;
    memcpy(buf, xml, xml_len);
    buf[xml_len] = '\0';

    int rc = -1;
    const char *pl_beg = strstr(buf, "<plist version=\"1.0\">");
    const char *pl_end = pl_beg ? strstr(pl_beg, "</plist>") : NULL;
    if (!pl_beg || !pl_end || pl_end <= pl_beg) goto out;

    /* 严禁 PathState */
    if (strstr(buf, "PathState") != NULL) goto out;

    /* Label == com.lili.jetpilotd */
    const char *lbl_k = strstr(pl_beg, "<key>Label</key>");
    if (!lbl_k || lbl_k >= pl_end) goto out;
    const char *lbl_v = jp_jb_skip_ws(lbl_k + strlen("<key>Label</key>"));
    static const char kExpectedLabel[] = "<string>" JP_JB_PLIST_LABEL "</string>";
    if (strncmp(lbl_v, kExpectedLabel, sizeof(kExpectedLabel) - 1) != 0) goto out;

    /* ProgramArguments == [prog0, "--launchd"] */
    const char *pa_k = strstr(pl_beg, "<key>ProgramArguments</key>");
    if (!pa_k || pa_k >= pl_end) goto out;
    const char *arr_beg = jp_jb_skip_ws(pa_k + strlen("<key>ProgramArguments</key>"));
    if (strncmp(arr_beg, "<array>", 7) != 0) goto out;
    const char *arr_end = strstr(arr_beg + 7, "</array>");
    if (!arr_end || arr_end >= pl_end) goto out;

    const char *s1_beg = jp_jb_skip_ws(arr_beg + 7);
    if (strncmp(s1_beg, "<string>", 8) != 0) goto out;
    const char *s1_val = s1_beg + 8;
    const char *s1_end = strstr(s1_val, "</string>");
    if (!s1_end || s1_end > arr_end || s1_end <= s1_val) goto out;

    size_t prog0_len = (size_t)(s1_end - s1_val);
    if (prog0_len == 0 || prog0_len > 1023) goto out;
    char prog0[1024];
    memcpy(prog0, s1_val, prog0_len);
    prog0[prog0_len] = '\0';
    if (!jp_jb_str_is_safe_xml_path(prog0)) goto out;

    const char *s2_beg = jp_jb_skip_ws(s1_end + 9);
    static const char kArg2[] = "<string>" JP_JB_LAUNCHD_ARG "</string>";
    if (strncmp(s2_beg, kArg2, sizeof(kArg2) - 1) != 0) goto out;
    const char *after_s2 = jp_jb_skip_ws(s2_beg + sizeof(kArg2) - 1);
    if (after_s2 != arr_end) goto out;

    /* RunAtLoad == <true/> */
    const char *ral_k = strstr(pl_beg, "<key>RunAtLoad</key>");
    if (!ral_k || ral_k >= pl_end) goto out;
    const char *ral_v = jp_jb_skip_ws(ral_k + strlen("<key>RunAtLoad</key>"));
    if (strncmp(ral_v, "<true/>", 7) != 0) goto out;

    /* KeepAlive == <dict><key>SuccessfulExit</key><false/></dict> */
    const char *ka_k = strstr(pl_beg, "<key>KeepAlive</key>");
    if (!ka_k || ka_k >= pl_end) goto out;
    const char *ka_d = jp_jb_skip_ws(ka_k + strlen("<key>KeepAlive</key>"));
    if (strncmp(ka_d, "<dict>", 6) != 0) goto out;
    const char *ka_end = strstr(ka_d + 6, "</dict>");
    if (!ka_end || ka_end >= pl_end) goto out;
    const char *se_k = strstr(ka_d + 6, "<key>SuccessfulExit</key>");
    if (!se_k || se_k >= ka_end) goto out;
    const char *se_v = jp_jb_skip_ws(se_k + strlen("<key>SuccessfulExit</key>"));
    if (strncmp(se_v, "<false/>", 8) != 0) goto out;

    /* ThrottleInterval == <integer>5</integer> */
    const char *ti_k = strstr(pl_beg, "<key>ThrottleInterval</key>");
    if (!ti_k || ti_k >= pl_end) goto out;
    const char *ti_v = jp_jb_skip_ws(ti_k + strlen("<key>ThrottleInterval</key>"));
    if (strncmp(ti_v, "<integer>5</integer>", 20) != 0) goto out;

    if (prog0_out && prog0_sz > 0) {
        if (prog0_len + 1 > prog0_sz) goto out;
        memcpy(prog0_out, prog0, prog0_len + 1);
    }
    rc = 0;

out:
    free(buf);
    return rc;
}

static inline int jp_jb_plist_has_v2_guard_keys(const char *xml, size_t xml_len) {
    if (!xml || xml_len == 0 || xml_len > JP_JB_PLIST_MAX_BYTES) return 0;
    if (memchr(xml, '\0', xml_len) != NULL) return 0;

    char *buf = (char *)malloc(xml_len + 1);
    if (!buf) return 0;
    memcpy(buf, xml, xml_len);
    buf[xml_len] = '\0';

    int ok = 0;
    const char *pl_beg = strstr(buf, "<plist version=\"1.0\">");
    const char *pl_end = pl_beg ? strstr(pl_beg, "</plist>") : NULL;
    if (!pl_beg || !pl_end || pl_end <= pl_beg) goto out;

    const char *pt_k = strstr(pl_beg, "<key>ProcessType</key>");
    if (!pt_k || pt_k >= pl_end) goto out;
    const char *pt_v = jp_jb_skip_ws(pt_k + strlen("<key>ProcessType</key>"));
    if (strncmp(pt_v, "<string>Standard</string>", 25) != 0) goto out;

    const char *epe_k = strstr(pl_beg, "<key>EnablePressuredExit</key>");
    if (!epe_k || epe_k >= pl_end) goto out;
    const char *epe_v = jp_jb_skip_ws(epe_k + strlen("<key>EnablePressuredExit</key>"));
    if (strncmp(epe_v, "<false/>", 8) != 0) goto out;

    const char *et_k = strstr(pl_beg, "<key>EnableTransactions</key>");
    if (!et_k || et_k >= pl_end) goto out;
    const char *et_v = jp_jb_skip_ws(et_k + strlen("<key>EnableTransactions</key>"));
    if (strncmp(et_v, "<false/>", 8) != 0) goto out;

    ok = 1;

out:
    free(buf);
    return ok;
}

static inline int jp_jb_build_plist_xml(const char *daemon_bin_path,
                                        char *out_buf, size_t out_sz,
                                        const char *allowed_prefix) {
    if (!out_buf || out_sz == 0) return -1;
    out_buf[0] = '\0';
    if (jp_jb_validate_daemon_path_ex(daemon_bin_path, allowed_prefix) != 0) return -1;

    int n = snprintf(out_buf, out_sz,
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
        "<plist version=\"1.0\">\n"
        "<dict>\n"
        "\t<key>Label</key>\n"
        "\t<string>%s</string>\n"
        "\t<key>ProgramArguments</key>\n"
        "\t<array>\n"
        "\t\t<string>%s</string>\n"
        "\t\t<string>%s</string>\n"
        "\t</array>\n"
        "\t<key>RunAtLoad</key>\n"
        "\t<true/>\n"
        "\t<key>KeepAlive</key>\n"
        "\t<dict>\n"
        "\t\t<key>SuccessfulExit</key>\n"
        "\t\t<false/>\n"
        "\t</dict>\n"
        "\t<key>ThrottleInterval</key>\n"
        "\t<integer>%d</integer>\n"
        "\t<key>ExitTimeOut</key>\n"
        "\t<integer>%d</integer>\n"
        "\t<key>UserName</key>\n"
        "\t<string>root</string>\n"
        "\t<key>GroupName</key>\n"
        "\t<string>wheel</string>\n"
        "\t<key>ProcessType</key>\n"
        "\t<string>Standard</string>\n"
        "\t<key>EnablePressuredExit</key>\n"
        "\t<false/>\n"
        "\t<key>EnableTransactions</key>\n"
        "\t<false/>\n"
        "</dict>\n"
        "</plist>\n",
        JP_JB_PLIST_LABEL,
        daemon_bin_path,
        JP_JB_LAUNCHD_ARG,
        JP_JB_THROTTLE_SEC,
        JP_JB_EXIT_TIMEOUT_SEC);
    if (n < 0 || (size_t)n >= out_sz) {
        out_buf[0] = '\0';
        return -1;
    }
    if (jp_jb_validate_plist_xml(out_buf, (size_t)n, NULL, 0) != 0 ||
        jp_jb_plist_has_v2_guard_keys(out_buf, (size_t)n) != 1) {
        out_buf[0] = '\0';
        return -1;
    }
    return 0;
}

static inline int jp_jb_extract_jbroot_from_plist(const char *plist_path,
                                                  char *jbroot_out,
                                                  size_t jbroot_sz) {
    if (jbroot_out && jbroot_sz > 0) jbroot_out[0] = '\0';
    if (!plist_path || !jbroot_out || jbroot_sz < 3) return -1;
    static const char kSuffix[] = "/" JP_JB_LAUNCHD_SUBDIR "/" JP_JB_PLIST_FILENAME;
    const size_t slen = sizeof(kSuffix) - 1;
    size_t plen = strlen(plist_path);
    if (plen <= slen) return -1;
    if (strcmp(plist_path + plen - slen, kSuffix) != 0) return -1;
    size_t prefix_len = plen - slen;
    while (prefix_len > 1 && plist_path[prefix_len - 1] == '/') {
        prefix_len--;
    }
    if (prefix_len < 2 || prefix_len >= jbroot_sz) return -1;
    memcpy(jbroot_out, plist_path, prefix_len);
    jbroot_out[prefix_len] = '\0';
    return 0;
}

static inline const char *jp_jb_normalize_program_path(const char *prog_path,
                                                       const char *active_jbroot) {
    const char *p = jp_jb_strip_private_var(prog_path);
    if (active_jbroot && active_jbroot[0]) {
        const char *jb_norm = jp_jb_strip_private_var(active_jbroot);
        size_t jb_len = strlen(jb_norm);
        while (jb_len > 1 && jb_norm[jb_len - 1] == '/') {
            jb_len--;
        }
        if (jb_len > 1 && strncmp(p, jb_norm, jb_len) == 0 && p[jb_len] == '/') {
            p += jb_len;
            if (strncmp(p, "/rootfs/", 8) == 0) {
                p += 7;
            }
            p = jp_jb_strip_private_var(p);
        }
    }
    return p;
}

static inline int jp_jb_program_matches_expected(const char *plist_path,
                                                 const char *prog0,
                                                 const char *expected_daemon_bin) {
    if (!prog0 || !expected_daemon_bin) return 0;

    char real_prog[PATH_MAX];
    char real_exp[PATH_MAX];
    if (realpath(prog0, real_prog) != NULL && realpath(expected_daemon_bin, real_exp) != NULL) {
        return (strcmp(real_prog, real_exp) == 0) ? 1 : 0;
    }

    char active_jbroot[1024];
    active_jbroot[0] = '\0';
    (void)jp_jb_extract_jbroot_from_plist(plist_path, active_jbroot, sizeof(active_jbroot));
    const char *norm_actual = jp_jb_normalize_program_path(prog0, active_jbroot);
    const char *norm_expect = jp_jb_strip_private_var(expected_daemon_bin);
    return (strcmp(norm_actual, norm_expect) == 0) ? 1 : 0;
}

static inline jp_jb_plist_state_t jp_jb_inspect_plist(const char *plist_path,
                                                      const char *expected_daemon_bin,
                                                      char *actual_prog_out,
                                                      size_t actual_prog_sz) {
    if (actual_prog_out && actual_prog_sz > 0) actual_prog_out[0] = '\0';
    if (!plist_path || !plist_path[0]) return JP_JB_PLIST_NOT_INSTALLED;

    struct stat st;
    if (lstat(plist_path, &st) != 0) {
        return (errno == ENOENT) ? JP_JB_PLIST_NOT_INSTALLED : JP_JB_PLIST_CORRUPT;
    }
    if (S_ISLNK(st.st_mode) || !S_ISREG(st.st_mode) ||
        st.st_size <= 0 || st.st_size > JP_JB_PLIST_MAX_BYTES) {
        return JP_JB_PLIST_CORRUPT;
    }

    int fd = open(plist_path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) {
        return (errno == ENOENT) ? JP_JB_PLIST_NOT_INSTALLED : JP_JB_PLIST_CORRUPT;
    }
    struct stat fst;
    if (fstat(fd, &fst) != 0 || !S_ISREG(fst.st_mode) ||
        fst.st_size <= 0 || fst.st_size > JP_JB_PLIST_MAX_BYTES) {
        close(fd);
        return JP_JB_PLIST_CORRUPT;
    }

    char *buf = (char *)malloc(JP_JB_PLIST_MAX_BYTES + 1);
    if (!buf) {
        close(fd);
        return JP_JB_PLIST_CORRUPT;
    }
    size_t total = 0;
    while (total <= JP_JB_PLIST_MAX_BYTES) {
        ssize_t n = read(fd, buf + total, (size_t)(JP_JB_PLIST_MAX_BYTES + 1) - total);
        if (n < 0) {
            if (errno == EINTR) continue;
            free(buf);
            close(fd);
            return JP_JB_PLIST_CORRUPT;
        }
        if (n == 0) break;
        total += (size_t)n;
    }
    close(fd);

    if (total == 0 || total > JP_JB_PLIST_MAX_BYTES) {
        free(buf);
        return JP_JB_PLIST_CORRUPT;
    }

    char prog0[1024];
    if (jp_jb_validate_plist_xml(buf, total, prog0, sizeof(prog0)) != 0) {
        jp_jb_extract_prog0_fallback(buf, total, actual_prog_out, actual_prog_sz);
        free(buf);
        return JP_JB_PLIST_CORRUPT;
    }
    int has_v2 = jp_jb_plist_has_v2_guard_keys(buf, total);
    free(buf);

    if (actual_prog_out && actual_prog_sz > 0) {
        size_t plen = strlen(prog0);
        if (plen >= actual_prog_sz) plen = actual_prog_sz - 1;
        memcpy(actual_prog_out, prog0, plen);
        actual_prog_out[plen] = '\0';
    }

    if (!has_v2) {
        return JP_JB_PLIST_STALE_PATH;
    }

    if (expected_daemon_bin != NULL) {
        return jp_jb_program_matches_expected(plist_path, prog0, expected_daemon_bin)
            ? JP_JB_PLIST_SYNCED : JP_JB_PLIST_STALE_PATH;
    }
    return JP_JB_PLIST_SYNCED;
}

enum {
    JP_JB_STEP_OK            = 0,
    JP_JB_STEP_BAD_TARGET    = 10, /* plist 目标路径/后缀/jbroot 白名单不合法 */
    JP_JB_STEP_BAD_JBROOT    = 11, /* jbroot 目录 lstat/非目录/symlink/属主或权限失败 */
    JP_JB_STEP_BAD_LD_DIR    = 12, /* Library 或 Library/LaunchDaemons 目录校验失败 */
    JP_JB_STEP_BAD_DAEMON    = 13, /* daemon 二进制路径校验失败 */
    JP_JB_STEP_BIN_NOEXEC    = 14, /* daemon 二进制 lstat/symlink 或 X_OK 失败 */
    JP_JB_STEP_XML_BUILD     = 15, /* plist XML 生成或自校验失败 */
    JP_JB_STEP_BAD_EXISTING  = 16, /* 已有 plist 为 symlink/非普通文件/属主或权限不合法 */
    JP_JB_STEP_TMP_OPEN      = 17, /* 临时文件 open(O_EXCL)/fstat/fchown/fchmod 失败 */
    JP_JB_STEP_WRITE_FSYNC   = 18, /* write/fsync/close 失败 */
    JP_JB_STEP_RENAME_UNLINK = 19, /* rename 或 unlink 失败 */
};

static inline int jp_jb_dir_stat_allowed(mode_t mode, uid_t uid, gid_t gid,
                                         int require_root_owner,
                                         int allow_root_group_write) {
    if (!S_ISDIR(mode) || S_ISLNK(mode)) return -1;
    if ((mode & 0002) != 0) return -1; /* 世界可写永远拒绝 */
    if ((mode & 0020) != 0) {
        if (!allow_root_group_write) return -1;
        if (require_root_owner && gid != 0) return -1;
    }
    if (require_root_owner && uid != 0) return -1;
    return 0;
}

static inline int jp_jb_check_dir_node_ex(const char *path,
                                          int require_root_owner,
                                          int allow_root_group_write) {
    struct stat st;
    if (lstat(path, &st) != 0) return -1;
    return jp_jb_dir_stat_allowed(st.st_mode, st.st_uid, st.st_gid,
                                  require_root_owner, allow_root_group_write);
}

static inline int jp_jb_check_dir_node(const char *path, int require_root_owner) {
    return jp_jb_check_dir_node_ex(path, require_root_owner, 0);
}

static inline int jp_jb_validate_plist_target_diag(const char *plist_path,
                                                   int require_root_owner,
                                                   const char *allowed_apps_root,
                                                   char *dir_out, size_t dir_out_sz,
                                                   int *step_out) {
    if (step_out) *step_out = JP_JB_STEP_OK;
    if (dir_out && dir_out_sz > 0) dir_out[0] = '\0';
    if (!jp_jb_str_is_safe_xml_path(plist_path)) {
        if (step_out) *step_out = JP_JB_STEP_BAD_TARGET;
        return -1;
    }

    static const char kRequiredSuffix[] = "/" JP_JB_LAUNCHD_SUBDIR "/" JP_JB_PLIST_FILENAME;
    const size_t suf_len = sizeof(kRequiredSuffix) - 1;
    size_t plen = strlen(plist_path);
    if (plen <= suf_len || strcmp(plist_path + plen - suf_len, kRequiredSuffix) != 0) {
        if (step_out) *step_out = JP_JB_STEP_BAD_TARGET;
        return -1;
    }

    size_t jb_len = plen - suf_len;
    if (jb_len <= 1 || jb_len >= 1024) {
        if (step_out) *step_out = JP_JB_STEP_BAD_TARGET;
        return -1;
    }
    char jbroot[1024];
    memcpy(jbroot, plist_path, jb_len);
    jbroot[jb_len] = '\0';

    if (allowed_apps_root != NULL) {
        size_t ar_len = strlen(allowed_apps_root);
        while (ar_len > 1 && allowed_apps_root[ar_len - 1] == '/') ar_len--;
        if (ar_len == 0 || jb_len <= ar_len + 1 ||
            strncmp(jbroot, allowed_apps_root, ar_len) != 0 ||
            jbroot[ar_len] != '/') {
            if (step_out) *step_out = JP_JB_STEP_BAD_TARGET;
            return -1;
        }
        const char *base = jbroot + ar_len + 1;
        if (strchr(base, '/') != NULL || !jp_jb_valid_jbroot_basename(base)) {
            if (step_out) *step_out = JP_JB_STEP_BAD_TARGET;
            return -1;
        }
    } else {
        int matched = 0;
        const char *norm = jp_jb_strip_private_var(jbroot);
        static const char kProdAppsPrefix[] = "/var/containers/Bundle/Application/";
        const size_t pa_len = sizeof(kProdAppsPrefix) - 1;
        if (strncmp(norm, kProdAppsPrefix, pa_len) == 0) {
            const char *base = norm + pa_len;
            if (strchr(base, '/') == NULL && jp_jb_valid_jbroot_basename(base)) {
                matched = 1;
            }
        }
        if (!matched) {
            char legacy_res[PATH_MAX];
            if (realpath(JP_JB_LEGACY_ROOTLESS, legacy_res) != NULL) {
                size_t l_len = strlen(legacy_res);
                while (l_len > 1 && legacy_res[l_len - 1] == '/') legacy_res[--l_len] = '\0';
                if (jp_jb_is_allowed_legacy_root_path(legacy_res) &&
                    (strcmp(jbroot, legacy_res) == 0 ||
                     strcmp(jp_jb_strip_private_var(jbroot), jp_jb_strip_private_var(legacy_res)) == 0)) {
                    matched = 1;
                }
            }
        }
        if (!matched) {
            if (step_out) *step_out = JP_JB_STEP_BAD_TARGET;
            return -1;
        }
    }

    char lib_dir[1280];
    char ld_dir[1280];
    if (jp_jb_join2(lib_dir, sizeof(lib_dir), jbroot, "Library") != 0 ||
        jp_jb_join2(ld_dir, sizeof(ld_dir), jbroot, JP_JB_LAUNCHD_SUBDIR) != 0) {
        if (step_out) *step_out = JP_JB_STEP_BAD_TARGET;
        return -1;
    }

    if (jp_jb_check_dir_node_ex(jbroot, require_root_owner, 0) != 0) {
        if (step_out) *step_out = JP_JB_STEP_BAD_JBROOT;
        return -1;
    }
    if (jp_jb_check_dir_node_ex(lib_dir, require_root_owner, 1) != 0 ||
        jp_jb_check_dir_node_ex(ld_dir, require_root_owner, 0) != 0) {
        if (step_out) *step_out = JP_JB_STEP_BAD_LD_DIR;
        return -1;
    }

    if (dir_out && dir_out_sz > 0) {
        size_t dlen = strlen(ld_dir);
        if (dlen + 1 > dir_out_sz) {
            if (step_out) *step_out = JP_JB_STEP_BAD_TARGET;
            return -1;
        }
        memcpy(dir_out, ld_dir, dlen + 1);
    }
    if (step_out) *step_out = JP_JB_STEP_OK;
    return 0;
}

static inline int jp_jb_validate_plist_target_ex(const char *plist_path,
                                                 int require_root_owner,
                                                 const char *allowed_apps_root,
                                                 char *dir_out, size_t dir_out_sz) {
    return jp_jb_validate_plist_target_diag(plist_path, require_root_owner, allowed_apps_root,
                                            dir_out, dir_out_sz, NULL);
}

static inline int jp_jb_write_plist_atomic_diag(const char *plist_path,
                                                const char *daemon_bin_path,
                                                int require_root_owner,
                                                const char *allowed_apps_root,
                                                const char *allowed_daemon_prefix,
                                                int *step_out) {
    if (step_out) *step_out = JP_JB_STEP_OK;

    char dir_path[1280];
    if (jp_jb_validate_plist_target_diag(plist_path, require_root_owner, allowed_apps_root,
                                         dir_path, sizeof(dir_path), step_out) != 0) {
        return -1;
    }
    if (jp_jb_validate_daemon_path_ex(daemon_bin_path, allowed_daemon_prefix) != 0) {
        if (step_out) *step_out = JP_JB_STEP_BAD_DAEMON;
        return -1;
    }
    struct stat bin_st;
    if (lstat(daemon_bin_path, &bin_st) != 0 ||
        !S_ISREG(bin_st.st_mode) || S_ISLNK(bin_st.st_mode) ||
        access(daemon_bin_path, X_OK) != 0) {
        if (step_out) *step_out = JP_JB_STEP_BIN_NOEXEC;
        return -1;
    }

    char xml[4096];
    if (jp_jb_build_plist_xml(daemon_bin_path, xml, sizeof(xml), allowed_daemon_prefix) != 0) {
        if (step_out) *step_out = JP_JB_STEP_XML_BUILD;
        return -1;
    }
    size_t xml_len = strlen(xml);

    struct stat existing_st;
    if (lstat(plist_path, &existing_st) == 0) {
        if (!S_ISREG(existing_st.st_mode) || S_ISLNK(existing_st.st_mode) ||
            (require_root_owner && (existing_st.st_uid != 0 || (existing_st.st_mode & 0022) != 0))) {
            if (step_out) *step_out = JP_JB_STEP_BAD_EXISTING;
            return -1;
        }
    } else if (errno != ENOENT) {
        if (step_out) *step_out = JP_JB_STEP_BAD_EXISTING;
        return -1;
    }

    char tmp_path[1408];
    int fd = -1;
    for (int attempt = 0; attempt < 4; attempt++) {
        char tmp_name[96];
        int tn = (attempt == 0)
            ? snprintf(tmp_name, sizeof(tmp_name), ".%s.tmp.%ld", JP_JB_PLIST_FILENAME, (long)getpid())
            : snprintf(tmp_name, sizeof(tmp_name), ".%s.tmp.%ld.%d", JP_JB_PLIST_FILENAME, (long)getpid(), attempt);
        if (tn < 0 || (size_t)tn >= sizeof(tmp_name)) {
            if (step_out) *step_out = JP_JB_STEP_TMP_OPEN;
            return -1;
        }
        if (jp_jb_join2(tmp_path, sizeof(tmp_path), dir_path, tmp_name) != 0) {
            if (step_out) *step_out = JP_JB_STEP_TMP_OPEN;
            return -1;
        }

        fd = open(tmp_path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
        if (fd >= 0) break;
        if (errno != EEXIST) {
            if (step_out) *step_out = JP_JB_STEP_TMP_OPEN;
            return -1;
        }
    }
    if (fd < 0) {
        if (step_out) *step_out = JP_JB_STEP_TMP_OPEN;
        return -1;
    }

    struct stat tst;
    if (fstat(fd, &tst) != 0 || !S_ISREG(tst.st_mode) ||
        (require_root_owner && fchown(fd, 0, 0) != 0) ||
        fchmod(fd, 0644) != 0) {
        if (step_out) *step_out = JP_JB_STEP_TMP_OPEN;
        goto fail;
    }

    size_t off = 0;
    while (off < xml_len) {
        ssize_t w = write(fd, xml + off, xml_len - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            if (step_out) *step_out = JP_JB_STEP_WRITE_FSYNC;
            goto fail;
        }
        if (w == 0) {
            if (step_out) *step_out = JP_JB_STEP_WRITE_FSYNC;
            goto fail;
        }
        off += (size_t)w;
    }
    if (fsync(fd) != 0) {
        if (step_out) *step_out = JP_JB_STEP_WRITE_FSYNC;
        goto fail;
    }
    if (close(fd) != 0) {
        fd = -1;
        if (step_out) *step_out = JP_JB_STEP_WRITE_FSYNC;
        goto fail;
    }
    fd = -1;

    if (rename(tmp_path, plist_path) != 0) {
        if (step_out) *step_out = JP_JB_STEP_RENAME_UNLINK;
        goto fail;
    }

    int dir_fd = open(dir_path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dir_fd >= 0) {
        (void)fsync(dir_fd);
        close(dir_fd);
    }
    if (step_out) *step_out = JP_JB_STEP_OK;
    return 0;

fail:
    if (fd >= 0) close(fd);
    unlink(tmp_path);
    return -1;
}

static inline int jp_jb_write_plist_atomic_ex(const char *plist_path,
                                              const char *daemon_bin_path,
                                              int require_root_owner,
                                              const char *allowed_apps_root,
                                              const char *allowed_daemon_prefix) {
    return jp_jb_write_plist_atomic_diag(plist_path, daemon_bin_path, require_root_owner,
                                         allowed_apps_root, allowed_daemon_prefix, NULL);
}

static inline int jp_jb_remove_plist_diag(const char *plist_path,
                                          int require_root_owner,
                                          const char *allowed_apps_root,
                                          int *step_out) {
    if (step_out) *step_out = JP_JB_STEP_OK;

    char dir_path[1280];
    if (jp_jb_validate_plist_target_diag(plist_path, require_root_owner, allowed_apps_root,
                                         dir_path, sizeof(dir_path), step_out) != 0) {
        return -1;
    }
    struct stat st;
    if (lstat(plist_path, &st) != 0) {
        if (errno == ENOENT) {
            if (step_out) *step_out = JP_JB_STEP_OK;
            return 0;
        }
        if (step_out) *step_out = JP_JB_STEP_BAD_EXISTING;
        return -1;
    }
    if (S_ISLNK(st.st_mode) || !S_ISREG(st.st_mode) ||
        (require_root_owner && (st.st_uid != 0 || (st.st_mode & 0022) != 0))) {
        if (step_out) *step_out = JP_JB_STEP_BAD_EXISTING;
        return -1;
    }
    if (unlink(plist_path) != 0) {
        if (step_out) *step_out = JP_JB_STEP_RENAME_UNLINK;
        return -1;
    }

    int dir_fd = open(dir_path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dir_fd >= 0) {
        (void)fsync(dir_fd);
        close(dir_fd);
    }
    if (step_out) *step_out = JP_JB_STEP_OK;
    return 0;
}

static inline int jp_jb_remove_plist_ex(const char *plist_path,
                                        int require_root_owner,
                                        const char *allowed_apps_root) {
    return jp_jb_remove_plist_diag(plist_path, require_root_owner, allowed_apps_root, NULL);
}

static inline int jp_jb_write_plist_atomic(const char *plist_path, const char *daemon_bin_path) {
    return jp_jb_write_plist_atomic_diag(plist_path, daemon_bin_path, 1, NULL, NULL, NULL);
}

static inline int jp_jb_remove_plist(const char *plist_path) {
    return jp_jb_remove_plist_diag(plist_path, 1, NULL, NULL);
}

#endif /* JP_JB_LAUNCHD_H */
