/*
 * jp_app_log.h — App 侧 32 KB 双文件轮转日志写入器（纯 C POSIX，mobile 写）
 *
 * 供 Objective-C App 与 Linux 回归单测共用，零外部依赖。
 */

#ifndef JP_APP_LOG_H
#define JP_APP_LOG_H

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define JP_APP_LOG_MAX_BYTES (32U * 1024U)

static inline int jp_app_log_append_line(const char *log_path,
                                         const char *old_path,
                                         size_t max_bytes,
                                         const char *line) {
    if (!log_path || !log_path[0] || !line) {
        errno = EINVAL;
        return -1;
    }
    if (max_bytes == 0) {
        max_bytes = JP_APP_LOG_MAX_BYTES;
    }

    struct stat st;
    if (lstat(log_path, &st) == 0) {
        if (S_ISLNK(st.st_mode) || !S_ISREG(st.st_mode)) {
            errno = EPERM;
            return -1;
        }
        if (st.st_size >= (off_t)max_bytes && old_path && old_path[0]) {
            struct stat ost;
            if (lstat(old_path, &ost) == 0 && S_ISLNK(ost.st_mode)) {
                (void)unlink(old_path);
            }
            (void)rename(log_path, old_path);
        }
    }

    int fd = open(log_path, O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_CLOEXEC, 0644);
    if (fd < 0) {
        return -1;
    }
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        int saved = errno ? errno : EPERM;
        close(fd);
        errno = saved;
        return -1;
    }

    time_t now = time(NULL);
    struct tm tm_val;
    localtime_r(&now, &tm_val);

    char buf[513];
    size_t pos = strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S ", &tm_val);
    if (pos == 0 || pos >= sizeof(buf) - 2) {
        pos = 0;
    }

    const size_t max_content = 511U; /* 保留末尾 '\n'，单行总上限 512 字节 */
    for (const char *p = line; *p && pos < max_content; p++) {
        char c = *p;
        if (c == '\r' || c == '\n') {
            c = ' ';
        }
        buf[pos++] = c;
    }
    buf[pos++] = '\n';
    buf[pos] = '\0';

    size_t written = 0;
    while (written < pos) {
        ssize_t w = write(fd, buf + written, pos - written);
        if (w < 0) {
            if (errno == EINTR) continue;
            int saved = errno;
            close(fd);
            errno = saved;
            return -1;
        }
        if (w == 0) {
            close(fd);
            errno = EIO;
            return -1;
        }
        written += (size_t)w;
    }

    close(fd);
    return 0;
}

#endif /* JP_APP_LOG_H */
