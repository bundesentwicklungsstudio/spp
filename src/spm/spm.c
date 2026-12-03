#ifdef _WIN32
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#ifndef _CRT_NONSTDC_NO_DEPRECATE
#define _CRT_NONSTDC_NO_DEPRECATE
#endif
#else
#define _POSIX_C_SOURCE 200809L
#endif

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <direct.h>
#include <io.h>
#ifndef PATH_MAX
#define PATH_MAX MAX_PATH
#endif
#ifndef S_ISREG
#define S_ISREG(m) (((m) & _S_IFMT) == _S_IFREG)
#endif
#ifndef S_ISDIR
#define S_ISDIR(m) (((m) & _S_IFMT) == _S_IFDIR)
#endif
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#endif

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

#define SpmMaxEntries 64
#define SpmMaxArchiveBytes (64u * 1024u * 1024u)

typedef enum {
    LogFatal = 0,
    LogError = 1,
    LogWarn = 2,
    LogInfo = 3,
    LogDebug = 4,
    LogTrace = 5
} SpmLogLevel;

static int globalVerbosity = 0;
static int globalQuietness = 0;

static SpmLogLevel effectiveLogLevel(void) {
    if (globalQuietness >= 3) return LogFatal;
    if (globalQuietness == 2) return LogError;
    if (globalQuietness == 1) return LogWarn;
    if (globalVerbosity >= 3) return LogTrace;
    if (globalVerbosity == 2) return LogTrace;
    if (globalVerbosity == 1) return LogDebug;
    return LogInfo;
}

static bool shouldShowSubprocessOutput(void) {
    return globalVerbosity >= 3 && globalQuietness == 0;
}

static void logOut(SpmLogLevel level, const char *fmt, ...) {
    if (level > effectiveLogLevel()) return;
    FILE *stream = (level <= LogWarn) ? stderr : stdout;
    const char *prefix = "info";
    if (level == LogFatal) prefix = "fatal";
    else if (level == LogError) prefix = "error";
    else if (level == LogWarn) prefix = "warning";
    else if (level == LogDebug) prefix = "debug";
    else if (level == LogTrace) prefix = "trace";
    fprintf(stream, "%s: ", prefix);
    va_list args;
    va_start(args, fmt);
    vfprintf(stream, fmt, args);
    va_end(args);
    fprintf(stream, "\n");
}

typedef struct {
    char **items;
    int count;
    int capacity;
} ArgList;

static void argListPush(ArgList *list, const char *arg) {
    if (list->count + 1 >= list->capacity) {
        int nextCap = list->capacity == 0 ? 16 : list->capacity * 2;
        char **grown = realloc(list->items, (size_t)nextCap * sizeof(char*));
        if (!grown) exit(1);
        list->items = grown;
        list->capacity = nextCap;
    }
    list->items[list->count++] = strdup(arg);
    list->items[list->count] = NULL;
}

static void argListFree(ArgList *list) {
    for (int i = 0; i < list->count; i++) free(list->items[i]);
    free(list->items);
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;
}

#ifdef _WIN32
static void appendWinQuotedArg(char **buf, size_t *len, size_t *cap, const char *arg) {
    bool needQuotes = (*arg == '\0');
    for (const char *p = arg; *p; p++) {
        if (*p == ' ' || *p == '\t' || *p == '"') {
            needQuotes = true;
            break;
        }
    }
    if (!needQuotes) {
        size_t alen = strlen(arg);
        while (*len + alen + 2 >= *cap) {
            *cap *= 2;
            char *g = realloc(*buf, *cap);
            if (!g) exit(1);
            *buf = g;
        }
        memcpy(*buf + *len, arg, alen);
        *len += alen;
        (*buf)[*len] = '\0';
        return;
    }
    if (*len + 2 >= *cap) { *cap *= 2; char *g = realloc(*buf, *cap); if (!g) exit(1); *buf = g; }
    (*buf)[(*len)++] = '"';
    const char *p = arg;
    while (*p) {
        size_t bsCount = 0;
        while (*p == '\\') { bsCount++; p++; }
        size_t needed = bsCount * 2 + 4;
        while (*len + needed >= *cap) {
            *cap *= 2;
            char *g = realloc(*buf, *cap);
            if (!g) exit(1);
            *buf = g;
        }
        if (*p == '\0') {
            for (size_t i = 0; i < bsCount * 2; i++) (*buf)[(*len)++] = '\\';
            break;
        } else if (*p == '"') {
            for (size_t i = 0; i < bsCount * 2 + 1; i++) (*buf)[(*len)++] = '\\';
            (*buf)[(*len)++] = '"';
            p++;
        } else {
            for (size_t i = 0; i < bsCount; i++) (*buf)[(*len)++] = '\\';
            (*buf)[(*len)++] = *p++;
        }
    }
    (*buf)[(*len)++] = '"';
    (*buf)[*len] = '\0';
}

static int runSubprocess(char *const argv[], bool quiet) {
    if (!argv || !argv[0]) return -1;
    size_t len = 0, cap = 256;
    char *cmdLine = malloc(cap);
    if (!cmdLine) return -1;
    cmdLine[0] = '\0';

    for (int i = 0; argv[i]; i++) {
        if (i > 0) {
            if (len + 2 >= cap) { cap *= 2; char *g = realloc(cmdLine, cap); if (!g) { free(cmdLine); return -1; } cmdLine = g; }
            cmdLine[len++] = ' ';
            cmdLine[len] = '\0';
        }
        appendWinQuotedArg(&cmdLine, &len, &cap, argv[i]);
    }

    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    ZeroMemory(&pi, sizeof(pi));

    HANDLE hNul = INVALID_HANDLE_VALUE;
    BOOL inheritHandles = FALSE;
    if (quiet) {
        SECURITY_ATTRIBUTES sa;
        sa.nLength = sizeof(sa);
        sa.lpSecurityDescriptor = NULL;
        sa.bInheritHandle = TRUE;
        hNul = CreateFileA("NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (hNul != INVALID_HANDLE_VALUE) {
            si.dwFlags = STARTF_USESTDHANDLES;
            si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
            si.hStdOutput = hNul;
            si.hStdError = hNul;
            inheritHandles = TRUE;
        }
    }

    BOOL ok = CreateProcessA(NULL, cmdLine, NULL, NULL, inheritHandles, 0, NULL, NULL, &si, &pi);
    free(cmdLine);
    if (hNul != INVALID_HANDLE_VALUE) CloseHandle(hNul);
    if (!ok) return -1;

    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return (int)exitCode;
}

static int runSubprocessCapture(char *const argv[], char *outBuf, size_t outCap) {
    if (!argv || !argv[0] || !outBuf || outCap == 0) return -1;
    outBuf[0] = '\0';
    size_t len = 0, cap = 256;
    char *cmdLine = malloc(cap);
    if (!cmdLine) return -1;
    cmdLine[0] = '\0';
    for (int i = 0; argv[i]; i++) {
        if (i > 0) {
            if (len + 2 >= cap) { cap *= 2; char *g = realloc(cmdLine, cap); if (!g) { free(cmdLine); return -1; } cmdLine = g; }
            cmdLine[len++] = ' ';
            cmdLine[len] = '\0';
        }
        appendWinQuotedArg(&cmdLine, &len, &cap, argv[i]);
    }
    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = NULL;
    sa.bInheritHandle = TRUE;
    HANDLE hRead = NULL, hWrite = NULL;
    if (!CreatePipe(&hRead, &hWrite, &sa, 0)) {
        free(cmdLine);
        return -1;
    }
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = hWrite;
    si.hStdError = hWrite;
    ZeroMemory(&pi, sizeof(pi));
    BOOL ok = CreateProcessA(NULL, cmdLine, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi);
    free(cmdLine);
    CloseHandle(hWrite);
    if (!ok) {
        CloseHandle(hRead);
        return -1;
    }
    size_t total = 0;
    DWORD nr = 0;
    char chunk[512];
    while (ReadFile(hRead, chunk, sizeof(chunk), &nr, NULL) && nr > 0) {
        size_t copyLen = (total + nr < outCap) ? (size_t)nr : (outCap - 1 - total);
        if (copyLen > 0) {
            memcpy(outBuf + total, chunk, copyLen);
            total += copyLen;
        }
    }
    outBuf[total] = '\0';
    CloseHandle(hRead);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return (int)exitCode;
}
#else
static int runSubprocess(char *const argv[], bool quiet) {
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        if (quiet) {
            int nullFd = open("/dev/null", O_WRONLY);
            if (nullFd >= 0) {
                dup2(nullFd, STDOUT_FILENO);
                dup2(nullFd, STDERR_FILENO);
                close(nullFd);
            }
        }
        execvp(argv[0], argv);
        _exit(127);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return -1;
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return -1;
}

static int runSubprocessCapture(char *const argv[], char *outBuf, size_t outCap) {
    if (!argv || !argv[0] || !outBuf || outCap == 0) return -1;
    outBuf[0] = '\0';
    int pipeFds[2];
    if (pipe(pipeFds) != 0) return -1;
    pid_t pid = fork();
    if (pid < 0) {
        close(pipeFds[0]);
        close(pipeFds[1]);
        return -1;
    }
    if (pid == 0) {
        close(pipeFds[0]);
        dup2(pipeFds[1], STDOUT_FILENO);
        dup2(pipeFds[1], STDERR_FILENO);
        close(pipeFds[1]);
        execvp(argv[0], argv);
        _exit(127);
    }
    close(pipeFds[1]);
    size_t total = 0;
    ssize_t nr;
    char chunk[512];
    while ((nr = read(pipeFds[0], chunk, sizeof(chunk))) > 0) {
        size_t copyLen = (total + (size_t)nr < outCap) ? (size_t)nr : (outCap - 1 - total);
        if (copyLen > 0) {
            memcpy(outBuf + total, chunk, copyLen);
            total += copyLen;
        }
    }
    outBuf[total] = '\0';
    close(pipeFds[0]);
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return -1;
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return -1;
}
#endif

static void trimNewline(char *str) {
    size_t len = strlen(str);
    while (len > 0 && (str[len - 1] == '\n' || str[len - 1] == '\r')) {
        str[--len] = '\0';
    }
}

static bool isIdentifierChars(const char *str) {
    if (!str || str[0] == '\0') return false;
    size_t len = strlen(str);
    if (len > 64) return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)str[i];
        if (!isalnum(ch) && ch != '_' && ch != '-') return false;
    }
    return true;
}

static bool isSafeVersionStr(const char *str) {
    if (!str || str[0] == '\0') return false;
    size_t len = strlen(str);
    if (len > 32) return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)str[i];
        if (!isalnum(ch) && ch != '.' && ch != '+' && ch != '-') return false;
    }
    return true;
}

static bool isSafeRelativeFile(const char *str) {
    if (!str || str[0] == '\0' || str[0] == '/' || str[0] == '\\' || str[0] == '-') return false;
    if (isalpha((unsigned char)str[0]) && str[1] == ':') return false;
    size_t len = strlen(str);
    if (len > 200) return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)str[i];
        if (ch == '\\' || ch <= 0x20) return false;
        if (str[i] == '.' && str[i + 1] == '.') {
            bool startBoundary = (i == 0 || str[i - 1] == '/');
            bool endBoundary = (str[i + 2] == '\0' || str[i + 2] == '/');
            if (startBoundary && endBoundary) return false;
        }
    }
    return true;
}

static bool isHttpUrl(const char *spec) {
    return spec && (strncmp(spec, "http://", 7) == 0 || strncmp(spec, "https://", 8) == 0);
}

static bool isUrlSpec(const char *spec) {
    if (!spec) return false;
    if (strncmp(spec, "url:", 4) == 0) return isHttpUrl(spec + 4);
    return isHttpUrl(spec);
}

static const char* stripUrlPrefix(const char *spec) {
    if (spec && strncmp(spec, "url:", 4) == 0) return spec + 4;
    return spec;
}

static bool isSafeHttpUrl(const char *url) {
    if (!isHttpUrl(url)) return false;
    size_t len = strlen(url);
    if (len >= 512) return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)url[i];
        if (ch <= 0x20 || ch == 0x7f || ch == '"' || ch == '\'') return false;
    }
    return true;
}

static void ensureDirSingle(const char *path) {
#ifdef _WIN32
    _mkdir(path);
#else
    mkdir(path, 0755);
#endif
}

static bool ensureDirRecursive(const char *path) {
    if (!path || !path[0]) return false;
    size_t len = strlen(path);
    char *buf = malloc(len + 1);
    if (!buf) return false;
    memcpy(buf, path, len + 1);
    size_t start = 1;
#ifdef _WIN32
    if (len >= 3 && isalpha((unsigned char)buf[0]) && buf[1] == ':' && (buf[2] == '/' || buf[2] == '\\')) start = 3;
    else if (len >= 2 && (buf[0] == '/' || buf[0] == '\\') && (buf[1] == '/' || buf[1] == '\\')) start = 2;
    for (char *p = buf + start; *p; p++) {
        if (*p == '/' || *p == '\\') {
            char saved = *p;
            *p = '\0';
            _mkdir(buf);
            *p = saved;
        }
    }
    struct stat st;
    bool ok = (_mkdir(buf) == 0 || errno == EEXIST || (stat(buf, &st) == 0 && S_ISDIR(st.st_mode)));
#else
    for (char *p = buf + start; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(buf, 0755);
            *p = '/';
        }
    }
    struct stat st;
    bool ok = (mkdir(buf, 0755) == 0 || errno == EEXIST || (stat(buf, &st) == 0 && S_ISDIR(st.st_mode)));
#endif
    free(buf);
    return ok;
}

static void removeDirRecursive(const char *dirPath) {
#ifdef _WIN32
    size_t baseLen = strlen(dirPath);
    char *pattern = malloc(baseLen + 3);
    if (!pattern) return;
    snprintf(pattern, baseLen + 3, "%s\\*", dirPath);
    WIN32_FIND_DATAA ffd;
    HANDLE hFind = FindFirstFileA(pattern, &ffd);
    free(pattern);
    if (hFind == INVALID_HANDLE_VALUE) return;
    do {
        if (strcmp(ffd.cFileName, ".") == 0 || strcmp(ffd.cFileName, "..") == 0) continue;
        size_t nameLen = strlen(ffd.cFileName);
        char *fullPath = malloc(baseLen + nameLen + 2);
        if (!fullPath) continue;
        snprintf(fullPath, baseLen + nameLen + 2, "%s\\%s", dirPath, ffd.cFileName);
        if (ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (ffd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) _rmdir(fullPath);
            else removeDirRecursive(fullPath);
        } else {
            DeleteFileA(fullPath);
        }
        free(fullPath);
    } while (FindNextFileA(hFind, &ffd));
    FindClose(hFind);
    _rmdir(dirPath);
#else
    DIR *dir = opendir(dirPath);
    if (!dir) return;
    struct dirent *entry;
    size_t baseLen = strlen(dirPath);
    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) continue;
        size_t nameLen = strlen(entry->d_name);
        char *fullPath = malloc(baseLen + nameLen + 2);
        if (!fullPath) continue;
        snprintf(fullPath, baseLen + nameLen + 2, "%s/%s", dirPath, entry->d_name);
        struct stat st;
        if (lstat(fullPath, &st) == 0 && S_ISDIR(st.st_mode)) {
            removeDirRecursive(fullPath);
        } else {
            unlink(fullPath);
        }
        free(fullPath);
    }
    closedir(dir);
    rmdir(dirPath);
#endif
}

static bool copyFileBinary(const char *srcPath, const char *dstPath) {
    FILE *in = fopen(srcPath, "rb");
    if (!in) return false;
    FILE *out = fopen(dstPath, "wb");
    if (!out) {
        fclose(in);
        return false;
    }
    char buf[8192];
    size_t nr;
    bool ok = true;
    while ((nr = fread(buf, 1, sizeof(buf), in)) > 0) {
        if (fwrite(buf, 1, nr, out) != nr) {
            ok = false;
            break;
        }
    }
    fclose(in);
    fclose(out);
    return ok;
}

static bool copyDirRecursive(const char *srcDir, const char *dstDir) {
    if (!ensureDirRecursive(dstDir)) return false;
#ifdef _WIN32
    size_t baseLen = strlen(srcDir);
    char *pattern = malloc(baseLen + 3);
    if (!pattern) return false;
    snprintf(pattern, baseLen + 3, "%s\\*", srcDir);
    WIN32_FIND_DATAA ffd;
    HANDLE hFind = FindFirstFileA(pattern, &ffd);
    free(pattern);
    if (hFind == INVALID_HANDLE_VALUE) return false;
    bool ok = true;
    do {
        if (strcmp(ffd.cFileName, ".") == 0 || strcmp(ffd.cFileName, "..") == 0) continue;
        if (strcmp(ffd.cFileName, ".git") == 0 || strcmp(ffd.cFileName, "dependencies") == 0) continue;
        char srcFull[PATH_MAX];
        char dstFull[PATH_MAX];
        snprintf(srcFull, sizeof(srcFull), "%s\\%s", srcDir, ffd.cFileName);
        snprintf(dstFull, sizeof(dstFull), "%s\\%s", dstDir, ffd.cFileName);
        if (ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!(ffd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                if (!copyDirRecursive(srcFull, dstFull)) { ok = false; break; }
            }
        } else {
            if (!copyFileBinary(srcFull, dstFull)) { ok = false; break; }
        }
    } while (FindNextFileA(hFind, &ffd));
    FindClose(hFind);
    return ok;
#else
    DIR *dir = opendir(srcDir);
    if (!dir) return false;
    struct dirent *entry;
    bool ok = true;
    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) continue;
        if (strcmp(entry->d_name, ".git") == 0 || strcmp(entry->d_name, "dependencies") == 0) continue;
        char srcFull[PATH_MAX];
        char dstFull[PATH_MAX];
        snprintf(srcFull, sizeof(srcFull), "%s/%s", srcDir, entry->d_name);
        snprintf(dstFull, sizeof(dstFull), "%s/%s", dstDir, entry->d_name);
        struct stat st;
        if (lstat(srcFull, &st) != 0) continue;
        if (S_ISLNK(st.st_mode)) continue;
        if (S_ISDIR(st.st_mode)) {
            if (!copyDirRecursive(srcFull, dstFull)) { ok = false; break; }
        } else if (S_ISREG(st.st_mode)) {
            if (!copyFileBinary(srcFull, dstFull)) { ok = false; break; }
        }
    }
    closedir(dir);
    return ok;
#endif
}

typedef struct {
    uint32_t state[8];
    uint64_t bitCount;
    uint8_t buffer[64];
    uint32_t roundConstants[64];
} Sha256Context;

static uint32_t rotr32(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32 - n));
}

static void computeSha256Constants(uint32_t h0[8], uint32_t k[64]) {
    int found = 0;
    uint32_t candidate = 2;
    while (found < 64) {
        bool isPrime = true;
        for (uint32_t d = 2; d * d <= candidate; d++) {
            if (candidate % d == 0) {
                isPrime = false;
                break;
            }
        }
        if (isPrime) {
            if (found < 8) {
                double root = sqrt((double)candidate);
                h0[found] = (uint32_t)floor((root - floor(root)) * 4294967296.0);
            }
            double cube = cbrt((double)candidate);
            k[found] = (uint32_t)floor((cube - floor(cube)) * 4294967296.0);
            found++;
        }
        candidate++;
    }
}

static void sha256Transform(Sha256Context *ctx, const uint8_t block[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)block[i * 4] << 24) |
               ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8) |
               ((uint32_t)block[i * 4 + 3]);
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint32_t a = ctx->state[0];
    uint32_t b = ctx->state[1];
    uint32_t c = ctx->state[2];
    uint32_t d = ctx->state[3];
    uint32_t e = ctx->state[4];
    uint32_t f = ctx->state[5];
    uint32_t g = ctx->state[6];
    uint32_t h = ctx->state[7];

    for (int i = 0; i < 64; i++) {
        uint32_t s1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t temp1 = h + s1 + ch + ctx->roundConstants[i] + w[i];
        uint32_t s0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = s0 + maj;
        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }

    ctx->state[0] += a;
    ctx->state[1] += b;
    ctx->state[2] += c;
    ctx->state[3] += d;
    ctx->state[4] += e;
    ctx->state[5] += f;
    ctx->state[6] += g;
    ctx->state[7] += h;
}

static void sha256Init(Sha256Context *ctx) {
    computeSha256Constants(ctx->state, ctx->roundConstants);
    ctx->bitCount = 0;
}

static void sha256Update(Sha256Context *ctx, const uint8_t *data, size_t len) {
    size_t idx = (size_t)((ctx->bitCount / 8) % 64);
    ctx->bitCount += (uint64_t)len * 8;
    size_t offset = 0;

    if (idx > 0 && idx + len >= 64) {
        size_t fill = 64 - idx;
        memcpy(ctx->buffer + idx, data, fill);
        sha256Transform(ctx, ctx->buffer);
        offset = fill;
        idx = 0;
    }
    while (offset + 64 <= len) {
        sha256Transform(ctx, data + offset);
        offset += 64;
    }
    if (offset < len) {
        memcpy(ctx->buffer + idx, data + offset, len - offset);
    }
}

static void sha256Final(Sha256Context *ctx, uint8_t digest[32]) {
    size_t idx = (size_t)((ctx->bitCount / 8) % 64);
    ctx->buffer[idx++] = 0x80;
    if (idx > 56) {
        while (idx < 64) ctx->buffer[idx++] = 0;
        sha256Transform(ctx, ctx->buffer);
        idx = 0;
    }
    while (idx < 56) ctx->buffer[idx++] = 0;
    uint64_t totalBits = ctx->bitCount;
    for (int i = 0; i < 8; i++) {
        ctx->buffer[63 - i] = (uint8_t)((totalBits >> (i * 8)) & 0xff);
    }
    sha256Transform(ctx, ctx->buffer);
    for (int i = 0; i < 8; i++) {
        digest[i * 4] = (uint8_t)((ctx->state[i] >> 24) & 0xff);
        digest[i * 4 + 1] = (uint8_t)((ctx->state[i] >> 16) & 0xff);
        digest[i * 4 + 2] = (uint8_t)((ctx->state[i] >> 8) & 0xff);
        digest[i * 4 + 3] = (uint8_t)(ctx->state[i] & 0xff);
    }
}

static bool computeFileSha256(const char *filePath, char outHex[80]) {
    FILE *f = fopen(filePath, "rb");
    if (!f) return false;
    Sha256Context ctx;
    sha256Init(&ctx);
    uint8_t chunk[4096];
    size_t nr;
    while ((nr = fread(chunk, 1, sizeof(chunk), f)) > 0) {
        sha256Update(&ctx, chunk, nr);
    }
    fclose(f);
    uint8_t digest[32];
    sha256Final(&ctx, digest);
    strcpy(outHex, "sha256:");
    for (int i = 0; i < 32; i++) {
        snprintf(outHex + 7 + i * 2, 3, "%02x", digest[i]);
    }
    return true;
}

static bool computeDirSha256(const char *dirPath, char outHex[80]) {
    char sePath[PATH_MAX];
    snprintf(sePath, sizeof(sePath), "%s/se.config.toml", dirPath);
    return computeFileSha256(sePath, outHex);
}

typedef struct {
    int major;
    int minor;
    int patch;
} SemVer;

static SemVer parseSemVer(const char *verStr) {
    SemVer v = { 0, 0, 0 };
    sscanf(verStr, "%d.%d.%d", &v.major, &v.minor, &v.patch);
    return v;
}

static int compareSemVer(SemVer a, SemVer b) {
    if (a.major != b.major) return a.major > b.major ? 1 : -1;
    if (a.minor != b.minor) return a.minor > b.minor ? 1 : -1;
    if (a.patch != b.patch) return a.patch > b.patch ? 1 : -1;
    return 0;
}

static bool matchesConstraint(const char *actualStr, const char *constraint) {
    if (!constraint || constraint[0] == '\0' || strcmp(constraint, "*") == 0) return true;
    SemVer actual = parseSemVer(actualStr);
    if (strncmp(constraint, ">=", 2) == 0) return compareSemVer(actual, parseSemVer(constraint + 2)) >= 0;
    if (strncmp(constraint, "<=", 2) == 0) return compareSemVer(actual, parseSemVer(constraint + 2)) <= 0;
    if (strncmp(constraint, "==", 2) == 0) return compareSemVer(actual, parseSemVer(constraint + 2)) == 0;
    if (constraint[0] == '>') return compareSemVer(actual, parseSemVer(constraint + 1)) > 0;
    if (constraint[0] == '<') return compareSemVer(actual, parseSemVer(constraint + 1)) < 0;
    return compareSemVer(actual, parseSemVer(constraint)) == 0;
}

typedef struct {
    char key[64];
    char value[256];
} ConfigPair;

typedef struct {
    char name[128];
    char version[64];
    char registryUrl[256];
    char libs[SpmMaxEntries][64];
    int libCount;
    ConfigPair scripts[SpmMaxEntries];
    int scriptCount;
    ConfigPair deps[SpmMaxEntries];
    int depCount;
    ConfigPair devDeps[SpmMaxEntries];
    int devDepCount;
    ConfigPair locals[SpmMaxEntries];
    int localCount;
} SpmConfig;

typedef struct {
    char name[128];
    char type[16];
    char version[64];
    char source[512];
    char checksum[80];
} LockPackage;

typedef struct {
    int version;
    LockPackage packages[SpmMaxEntries * 2];
    int packageCount;
} LockFile;

static void stripQuotes(const char *src, char *dest, size_t maxLen) {
    const char *q1 = strchr(src, '"');
    const char *q2 = q1 ? strchr(q1 + 1, '"') : NULL;
    if (q1 && q2) {
        size_t len = (size_t)(q2 - q1 - 1);
        if (len >= maxLen) len = maxLen - 1;
        memcpy(dest, q1 + 1, len);
        dest[len] = '\0';
    } else {
        dest[0] = '\0';
    }
}

static bool loadSpmConfig(SpmConfig *cfg, bool required) {
    memset(cfg, 0, sizeof(SpmConfig));
    strcpy(cfg->name, "app");
    strcpy(cfg->version, "0.1.0");
    strcpy(cfg->registryUrl, "https://get.spp.fdsworks.dpdns.org");
    strcpy(cfg->libs[0], "m");
    cfg->libCount = 1;

    FILE *f = fopen("spm.config.toml", "r");
    if (!f) {
        if (required) {
            logOut(LogFatal, "spm.config.toml not found in current directory");
            return false;
        }
        return true;
    }
    cfg->libCount = 0;

    char section[64] = "";
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        char *hash = strchr(line, '#');
        if (hash) *hash = '\0';
        trimNewline(line);

        char *trim = line;
        while (*trim == ' ' || *trim == '\t') trim++;
        if (*trim == '\0') continue;

        if (trim[0] == '[') {
            char *end = strchr(trim, ']');
            if (end) {
                size_t slen = (size_t)(end - trim - 1);
                if (slen >= sizeof(section)) slen = sizeof(section) - 1;
                memcpy(section, trim + 1, slen);
                section[slen] = '\0';
            }
            continue;
        }

        char *eq = strchr(trim, '=');
        if (!eq) continue;
        *eq = '\0';
        char *key = trim;
        char *val = eq + 1;

        char *kend = key + strlen(key) - 1;
        while (kend > key && (*kend == ' ' || *kend == '\t')) *kend-- = '\0';

        if (strcmp(section, "init") == 0) {
            if (strcmp(key, "name") == 0) stripQuotes(val, cfg->name, sizeof(cfg->name));
            else if (strcmp(key, "version") == 0) stripQuotes(val, cfg->version, sizeof(cfg->version));
            else if (strcmp(key, "libs") == 0) {
                char *cursor = val;
                while ((cursor = strchr(cursor, '"')) != NULL) {
                    char *endQ = strchr(cursor + 1, '"');
                    if (!endQ) break;
                    int len = (int)(endQ - cursor - 1);
                    if (cfg->libCount < SpmMaxEntries && len < 64) {
                        memcpy(cfg->libs[cfg->libCount], cursor + 1, (size_t)len);
                        cfg->libs[cfg->libCount][len] = '\0';
                        cfg->libCount++;
                    }
                    cursor = endQ + 1;
                }
            }
        } else if (strcmp(section, "registry") == 0) {
            if (strcmp(key, "url") == 0) stripQuotes(val, cfg->registryUrl, sizeof(cfg->registryUrl));
        } else if (strcmp(section, "scripts") == 0 && cfg->scriptCount < SpmMaxEntries) {
            strncpy(cfg->scripts[cfg->scriptCount].key, key, 63);
            stripQuotes(val, cfg->scripts[cfg->scriptCount].value, 255);
            cfg->scriptCount++;
        } else if (strcmp(section, "dependencies") == 0 && cfg->depCount < SpmMaxEntries) {
            strncpy(cfg->deps[cfg->depCount].key, key, 63);
            stripQuotes(val, cfg->deps[cfg->depCount].value, 255);
            cfg->depCount++;
        } else if (strcmp(section, "dev-dependencies") == 0 && cfg->devDepCount < SpmMaxEntries) {
            strncpy(cfg->devDeps[cfg->devDepCount].key, key, 63);
            stripQuotes(val, cfg->devDeps[cfg->devDepCount].value, 255);
            cfg->devDepCount++;
        } else if (strcmp(section, "local") == 0 && cfg->localCount < SpmMaxEntries) {
            strncpy(cfg->locals[cfg->localCount].key, key, 63);
            stripQuotes(val, cfg->locals[cfg->localCount].value, 255);
            cfg->localCount++;
        }
    }

    fclose(f);
    return true;
}

static bool loadLockFile(LockFile *lock) {
    memset(lock, 0, sizeof(LockFile));
    FILE *f = fopen("spm.lock", "r");
    if (!f) return false;
    char line[512];
    int activeIdx = -1;
    while (fgets(line, sizeof(line), f)) {
        char *hash = strchr(line, '#');
        if (hash) *hash = '\0';
        trimNewline(line);
        char *trim = line;
        while (*trim == ' ' || *trim == '\t') trim++;
        if (*trim == '\0') continue;
        if (strncmp(trim, "[package.", 9) == 0) {
            char *end = strchr(trim, ']');
            if (end && lock->packageCount < SpmMaxEntries * 2) {
                activeIdx = lock->packageCount++;
                size_t nlen = (size_t)(end - (trim + 9));
                if (nlen >= sizeof(lock->packages[activeIdx].name)) {
                    nlen = sizeof(lock->packages[activeIdx].name) - 1;
                }
                memcpy(lock->packages[activeIdx].name, trim + 9, nlen);
                lock->packages[activeIdx].name[nlen] = '\0';
            }
            continue;
        }
        char *eq = strchr(trim, '=');
        if (!eq) continue;
        *eq = '\0';
        char *key = trim;
        char *val = eq + 1;
        char *kend = key + strlen(key) - 1;
        while (kend > key && (*kend == ' ' || *kend == '\t')) *kend-- = '\0';
        if (activeIdx < 0) {
            if (strcmp(key, "version") == 0) lock->version = atoi(val);
        } else {
            LockPackage *pkg = &lock->packages[activeIdx];
            if (strcmp(key, "type") == 0) stripQuotes(val, pkg->type, sizeof(pkg->type));
            else if (strcmp(key, "version") == 0) stripQuotes(val, pkg->version, sizeof(pkg->version));
            else if (strcmp(key, "source") == 0) stripQuotes(val, pkg->source, sizeof(pkg->source));
            else if (strcmp(key, "checksum") == 0) stripQuotes(val, pkg->checksum, sizeof(pkg->checksum));
        }
    }
    fclose(f);
    return true;
}

static bool writeLockFile(const LockFile *lock) {
    FILE *f = fopen("spm.lock", "w");
    if (!f) return false;
    fprintf(f, "# This file is automatically generated by spm. Do not edit manually.\n");
    fprintf(f, "version = 1\n\n");
    for (int i = 0; i < lock->packageCount; i++) {
        const LockPackage *pkg = &lock->packages[i];
        fprintf(f, "[package.%s]\n", pkg->name);
        fprintf(f, "type = \"%s\"\n", pkg->type);
        fprintf(f, "version = \"%s\"\n", pkg->version);
        fprintf(f, "source = \"%s\"\n", pkg->source);
        if (pkg->checksum[0]) fprintf(f, "checksum = \"%s\"\n", pkg->checksum);
        fprintf(f, "\n");
    }
    fclose(f);
    return true;
}

static const LockPackage* findLockPackage(const LockFile *lock, const char *name) {
    for (int i = 0; i < lock->packageCount; i++) {
        if (strcmp(lock->packages[i].name, name) == 0) return &lock->packages[i];
    }
    return NULL;
}

static void upsertLockPackage(LockFile *lock, const LockPackage *entry) {
    for (int i = 0; i < lock->packageCount; i++) {
        if (strcmp(lock->packages[i].name, entry->name) == 0) {
            lock->packages[i] = *entry;
            return;
        }
    }
    if (lock->packageCount < SpmMaxEntries * 2) {
        lock->packages[lock->packageCount++] = *entry;
    }
}

static bool verifyLockSync(const SpmConfig *cfg, const LockFile *lock) {
    if (lock->version != 1) return false;
    int totalCfgDeps = 0;
    const ConfigPair *groups[2] = { cfg->deps, cfg->devDeps };
    int counts[2] = { cfg->depCount, cfg->devDepCount };
    for (int g = 0; g < 2; g++) {
        for (int i = 0; i < counts[g]; i++) {
            totalCfgDeps++;
            const LockPackage *lp = findLockPackage(lock, groups[g][i].key);
            if (!lp) {
                logOut(LogError, "lock mismatch: '%s' missing from spm.lock", groups[g][i].key);
                return false;
            }
            if (isUrlSpec(groups[g][i].value)) {
                const char *expectedUrl = stripUrlPrefix(groups[g][i].value);
                if (strcmp(lp->type, "url") != 0 || strcmp(lp->source, expectedUrl) != 0) {
                    logOut(LogError, "lock mismatch: url changed for '%s'", groups[g][i].key);
                    return false;
                }
            } else if (!matchesConstraint(lp->version, groups[g][i].value)) {
                logOut(LogError, "lock mismatch: '%s' locked at %s, config requires %s",
                       groups[g][i].key, lp->version, groups[g][i].value);
                return false;
            }
        }
    }
    if (lock->packageCount != totalCfgDeps) {
        logOut(LogError, "lock mismatch: spm.lock has %d entries, spm.config.toml has %d",
               lock->packageCount, totalCfgDeps);
        return false;
    }
    return true;
}

static bool upsertConfigSectionKey(const char *sectionName, const char *key, const char *value) {
    FILE *in = fopen("spm.config.toml", "r");
    if (!in) return false;

    size_t cap = 4096;
    size_t count = 0;
    char **lines = malloc(cap * sizeof(char*));
    if (!lines) {
        fclose(in);
        return false;
    }

    char lineBuf[1024];
    while (fgets(lineBuf, sizeof(lineBuf), in)) {
        if (count >= cap) {
            cap *= 2;
            char **grown = realloc(lines, cap * sizeof(char*));
            if (!grown) {
                fclose(in);
                return false;
            }
            lines = grown;
        }
        lines[count++] = strdup(lineBuf);
    }
    fclose(in);

    int sectionLine = -1;
    int nextSectionLine = (int)count;
    int existingKeyLine = -1;
    char targetHeader[96];
    snprintf(targetHeader, sizeof(targetHeader), "[%s]", sectionName);

    bool inTarget = false;
    for (int i = 0; i < (int)count; i++) {
        char copy[1024];
        strncpy(copy, lines[i], sizeof(copy) - 1);
        copy[sizeof(copy) - 1] = '\0';
        char *hash = strchr(copy, '#');
        if (hash) *hash = '\0';
        trimNewline(copy);
        char *trim = copy;
        while (*trim == ' ' || *trim == '\t') trim++;
        if (trim[0] == '[') {
            if (inTarget) {
                nextSectionLine = i;
                break;
            }
            if (strncmp(trim, targetHeader, strlen(targetHeader)) == 0) {
                inTarget = true;
                sectionLine = i;
            }
            continue;
        }
        if (inTarget && *trim != '\0') {
            char *eq = strchr(trim, '=');
            if (eq) {
                *eq = '\0';
                char *k = trim;
                char *kend = k + strlen(k) - 1;
                while (kend > k && (*kend == ' ' || *kend == '\t')) *kend-- = '\0';
                if (strcmp(k, key) == 0) {
                    existingKeyLine = i;
                    break;
                }
            }
        }
    }

    FILE *out = fopen("spm.config.toml", "w");
    if (!out) {
        for (size_t i = 0; i < count; i++) free(lines[i]);
        free(lines);
        return false;
    }

    if (existingKeyLine >= 0) {
        for (int i = 0; i < (int)count; i++) {
            if (i == existingKeyLine) fprintf(out, "%s = \"%s\"\n", key, value);
            else fputs(lines[i], out);
        }
    } else if (sectionLine >= 0) {
        int insertAt = nextSectionLine;
        while (insertAt > sectionLine + 1 && lines[insertAt - 1][0] == '\n') insertAt--;
        for (int i = 0; i < (int)count; i++) {
            if (i == insertAt) fprintf(out, "%s = \"%s\"\n", key, value);
            fputs(lines[i], out);
        }
        if (insertAt == (int)count) fprintf(out, "%s = \"%s\"\n", key, value);
    } else {
        for (int i = 0; i < (int)count; i++) fputs(lines[i], out);
        fprintf(out, "\n[%s]\n%s = \"%s\"\n", sectionName, key, value);
    }

    fclose(out);
    for (size_t i = 0; i < count; i++) free(lines[i]);
    free(lines);
    return true;
}

typedef struct {
    char name[128];
    char version[64];
    char header[128];
    char sources[32][128];
    int sourceCount;
    char libs[32][64];
    int libCount;
    ConfigPair deps[SpmMaxEntries];
    int depCount;
} SeManifest;

static bool readSeManifest(const char *seConfigPath, SeManifest *out) {
    memset(out, 0, sizeof(SeManifest));
    strcpy(out->version, "0.0.0");
    FILE *f = fopen(seConfigPath, "r");
    if (!f) return false;
    char section[64] = "";
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        char *hash = strchr(line, '#');
        if (hash) *hash = '\0';
        trimNewline(line);
        char *trim = line;
        while (*trim == ' ' || *trim == '\t') trim++;
        if (*trim == '\0') continue;
        if (trim[0] == '[') {
            char *end = strchr(trim, ']');
            if (end) {
                size_t slen = (size_t)(end - trim - 1);
                if (slen >= sizeof(section)) slen = sizeof(section) - 1;
                memcpy(section, trim + 1, slen);
                section[slen] = '\0';
            }
            continue;
        }
        char *eq = strchr(trim, '=');
        if (!eq) continue;
        *eq = '\0';
        char *key = trim;
        char *val = eq + 1;
        char *kend = key + strlen(key) - 1;
        while (kend > key && (*kend == ' ' || *kend == '\t')) *kend-- = '\0';

        if (section[0] == '\0' || strcmp(section, "init") == 0) {
            if (strcmp(key, "name") == 0) stripQuotes(val, out->name, sizeof(out->name));
            else if (strcmp(key, "version") == 0) stripQuotes(val, out->version, sizeof(out->version));
            else if (strcmp(key, "header") == 0) stripQuotes(val, out->header, sizeof(out->header));
            else if (strcmp(key, "sources") == 0) {
                char *cursor = val;
                while ((cursor = strchr(cursor, '"')) != NULL) {
                    char *endQ = strchr(cursor + 1, '"');
                    if (!endQ) break;
                    int len = (int)(endQ - cursor - 1);
                    if (out->sourceCount < 32 && len < 128) {
                        memcpy(out->sources[out->sourceCount], cursor + 1, (size_t)len);
                        out->sources[out->sourceCount][len] = '\0';
                        out->sourceCount++;
                    }
                    cursor = endQ + 1;
                }
            } else if (strcmp(key, "libs") == 0) {
                char *cursor = val;
                while ((cursor = strchr(cursor, '"')) != NULL) {
                    char *endQ = strchr(cursor + 1, '"');
                    if (!endQ) break;
                    int len = (int)(endQ - cursor - 1);
                    if (out->libCount < 32 && len < 64) {
                        memcpy(out->libs[out->libCount], cursor + 1, (size_t)len);
                        out->libs[out->libCount][len] = '\0';
                        out->libCount++;
                    }
                    cursor = endQ + 1;
                }
            }
        } else if (strcmp(section, "dependencies") == 0 && out->depCount < SpmMaxEntries) {
            strncpy(out->deps[out->depCount].key, key, 63);
            stripQuotes(val, out->deps[out->depCount].value, 255);
            out->depCount++;
        }
    }
    fclose(f);
    return true;
}

static bool findInPath(const char *binName, char *outPath, size_t maxLen) {
    const char *pathEnv = getenv("PATH");
    if (!pathEnv) return false;
    char *copy = strdup(pathEnv);
    if (!copy) return false;
#ifdef _WIN32
    const char *delim = ";";
#else
    const char *delim = ":";
#endif
    char *tok = strtok(copy, delim);
    while (tok) {
        char candidate[PATH_MAX];
        snprintf(candidate, sizeof(candidate), "%s/%s", tok, binName);
#ifdef _WIN32
        if (_access(candidate, 0) == 0) {
#else
        if (access(candidate, X_OK) == 0) {
#endif
            strncpy(outPath, candidate, maxLen - 1);
            outPath[maxLen - 1] = '\0';
            free(copy);
            return true;
        }
        tok = strtok(NULL, delim);
    }
    free(copy);
    return false;
}

static void resolveCompilerPrefix(char *outPrefix, size_t maxLen) {
    char binPath[PATH_MAX] = "";
#ifdef _WIN32
    if (!findInPath("sppc.exe", binPath, sizeof(binPath)) &&
        !findInPath("spm.exe", binPath, sizeof(binPath))) {
        GetModuleFileNameA(NULL, binPath, sizeof(binPath));
    }
#elif defined(__APPLE__)
    if (!findInPath("sppc", binPath, sizeof(binPath))) {
        uint32_t sz = sizeof(binPath);
        if (_NSGetExecutablePath(binPath, &sz) != 0) binPath[0] = '\0';
    }
#else
    if (!findInPath("sppc", binPath, sizeof(binPath))) {
        ssize_t n = readlink("/proc/self/exe", binPath, sizeof(binPath) - 1);
        if (n > 0) binPath[n] = '\0';
    }
#endif
    if (binPath[0]) {
        char resolved[PATH_MAX];
#ifdef _WIN32
        if (_fullpath(resolved, binPath, sizeof(resolved))) {
#else
        if (realpath(binPath, resolved)) {
#endif
            char *lastSep = strrchr(resolved, '/');
            char *lastBsep = strrchr(resolved, '\\');
            if (lastBsep && (!lastSep || lastBsep > lastSep)) lastSep = lastBsep;
            if (lastSep) *lastSep = '\0';
            lastSep = strrchr(resolved, '/');
            lastBsep = strrchr(resolved, '\\');
            if (lastBsep && (!lastSep || lastBsep > lastSep)) lastSep = lastBsep;
            if (lastSep && (strcmp(lastSep + 1, "bin") == 0)) {
                *lastSep = '\0';
                strncpy(outPrefix, resolved, maxLen - 1);
                outPrefix[maxLen - 1] = '\0';
                return;
            }
        }
    }
#ifdef _WIN32
    const char *localApp = getenv("LOCALAPPDATA");
    snprintf(outPrefix, maxLen, "%s\\spp", localApp ? localApp : ".");
#else
    const char *home = getenv("HOME");
    snprintf(outPrefix, maxLen, "%s/.local", home ? home : "/usr/local");
#endif
}

static void getGlobalModulesDir(char *outDir, size_t maxLen) {
    char prefix[PATH_MAX];
    resolveCompilerPrefix(prefix, sizeof(prefix));
#ifdef _WIN32
    snprintf(outDir, maxLen, "%s\\lib\\spp\\modules", prefix);
#else
    snprintf(outDir, maxLen, "%s/lib/spp/modules", prefix);
#endif
}

static bool resolveStdPackagePath(const char *pkgName, char *outSePath, size_t maxLen, char *outVersion, size_t verMax) {
    char candidates[4][PATH_MAX];
    int count = 0;
    snprintf(candidates[count++], PATH_MAX, "lib/%s/se.config.toml", pkgName);
    const char *sppHome = getenv("SPP_HOME");
    if (sppHome && sppHome[0]) {
        snprintf(candidates[count++], PATH_MAX, "%s/lib/%s/se.config.toml", sppHome, pkgName);
    }
    char prefix[PATH_MAX];
    resolveCompilerPrefix(prefix, sizeof(prefix));
    snprintf(candidates[count++], PATH_MAX, "%s/lib/spp/lib/%s/se.config.toml", prefix, pkgName);
    snprintf(candidates[count++], PATH_MAX, "/usr/local/lib/spp/lib/%s/se.config.toml", pkgName);

    for (int i = 0; i < count; i++) {
        SeManifest man;
        if (readSeManifest(candidates[i], &man)) {
            strncpy(outSePath, candidates[i], maxLen - 1);
            outSePath[maxLen - 1] = '\0';
            if (outVersion && verMax > 0) {
                strncpy(outVersion, man.version, verMax - 1);
                outVersion[verMax - 1] = '\0';
            }
            return true;
        }
    }
    return false;
}

static bool resolveInstalledModulePath(const char *pkgName, char *outSePath, size_t maxLen, char *outVersion, size_t verMax) {
    char candidates[5][PATH_MAX];
    int count = 0;
    snprintf(candidates[count++], PATH_MAX, "dependencies/%s/se.config.toml", pkgName);

    char globalDir[PATH_MAX];
    getGlobalModulesDir(globalDir, sizeof(globalDir));
    snprintf(candidates[count++], PATH_MAX, "%s/%s/se.config.toml", globalDir, pkgName);

#ifndef _WIN32
    const char *home = getenv("HOME");
    if (home && home[0]) {
        snprintf(candidates[count++], PATH_MAX, "%s/.local/lib/spp/modules/%s/se.config.toml", home, pkgName);
    }
    snprintf(candidates[count++], PATH_MAX, "/usr/local/lib/spp/modules/%s/se.config.toml", pkgName);
    snprintf(candidates[count++], PATH_MAX, "/usr/lib/spp/modules/%s/se.config.toml", pkgName);
#endif

    for (int i = 0; i < count; i++) {
        SeManifest man;
        if (readSeManifest(candidates[i], &man)) {
            strncpy(outSePath, candidates[i], maxLen - 1);
            outSePath[maxLen - 1] = '\0';
            if (outVersion && verMax > 0) {
                strncpy(outVersion, man.version, verMax - 1);
                outVersion[verMax - 1] = '\0';
            }
            return true;
        }
    }
    return false;
}

static bool isSafeTarEntryPath(const char *entry) {
    if (!entry || entry[0] == '\0') return true;
    if (entry[0] == '/' || entry[0] == '\\') return false;
    if (isalpha((unsigned char)entry[0]) && entry[1] == ':') return false;
    size_t len = strlen(entry);
    for (size_t i = 0; i < len; i++) {
        if (entry[i] == '\\') return false;
        if (entry[i] == '.' && entry[i + 1] == '.') {
            bool startOk = (i == 0 || entry[i - 1] == '/');
            bool endOk = (entry[i + 2] == '\0' || entry[i + 2] == '/');
            if (startOk && endOk) return false;
        }
    }
    return true;
}

static bool inspectArchiveLayout(const char *archivePath, bool *shouldStripTopDir) {
    *shouldStripTopDir = false;
    char listing[65536];
    char *listArgs[] = { "tar", "-tf", (char*)archivePath, NULL };
    if (runSubprocessCapture(listArgs, listing, sizeof(listing)) != 0) {
        logOut(LogError, "unable to inspect archive '%s'", archivePath);
        return false;
    }

    char topPrefix[128] = "";
    bool uniformTop = true;
    bool hasRootManifest = false;
    bool hasSubManifest = false;
    int entryCount = 0;

    char *line = strtok(listing, "\r\n");
    while (line) {
        if (line[0] != '\0') {
            if (!isSafeTarEntryPath(line)) {
                logOut(LogFatal, "unsafe path in archive: '%s'", line);
                return false;
            }
            entryCount++;
            if (entryCount > 4096) {
                logOut(LogFatal, "archive exceeds entry count limit");
                return false;
            }
            const char *clean = (strncmp(line, "./", 2) == 0) ? line + 2 : line;
            if (strcmp(clean, "se.config.toml") == 0) hasRootManifest = true;
            const char *slash = strchr(clean, '/');
            if (slash) {
                size_t plen = (size_t)(slash - clean);
                char curTop[128];
                if (plen >= sizeof(curTop)) plen = sizeof(curTop) - 1;
                memcpy(curTop, clean, plen);
                curTop[plen] = '\0';
                if (topPrefix[0] == '\0') strcpy(topPrefix, curTop);
                else if (strcmp(topPrefix, curTop) != 0) uniformTop = false;
                if (strcmp(slash + 1, "se.config.toml") == 0) hasSubManifest = true;
            } else if (clean[0] != '\0') {
                uniformTop = false;
            }
        }
        line = strtok(NULL, "\r\n");
    }

    if (!hasRootManifest && uniformTop && hasSubManifest) {
        *shouldStripTopDir = true;
    }
    return entryCount > 0;
}

static bool downloadWithHeaders(const char *url, const char *outArchive, const char *outHeaders) {
    char *curlArgs[] = {
        "curl",
        "-f",
        "-L",
        "-sS",
        "--proto",
        "=http,https",
        "--max-filesize",
        "67108864",
        "-D",
        (char*)outHeaders,
        "-o",
        (char*)outArchive,
        (char*)url,
        NULL
    };
    logOut(LogDebug, "fetching %s", url);
    int rc = runSubprocess(curlArgs, !shouldShowSubprocessOutput());
    return rc == 0;
}

static void parseResponseHeader(const char *headerFile, const char *targetHeader, char *outVal, size_t maxLen) {
    outVal[0] = '\0';
    FILE *f = fopen(headerFile, "r");
    if (!f) return;
    char line[512];
    size_t hlen = strlen(targetHeader);
    while (fgets(line, sizeof(line), f)) {
        trimNewline(line);
        if (strncasecmp(line, targetHeader, hlen) == 0 && line[hlen] == ':') {
            const char *val = line + hlen + 1;
            while (*val == ' ' || *val == '\t') val++;
            strncpy(outVal, val, maxLen - 1);
            outVal[maxLen - 1] = '\0';
        }
    }
    fclose(f);
}

static void extractNameFromUrl(const char *url, char *outName, size_t maxLen) {
    const char *slash = strrchr(url, '/');
    const char *base = slash ? slash + 1 : url;
    strncpy(outName, base, maxLen - 1);
    outName[maxLen - 1] = '\0';
    char *q = strchr(outName, '?');
    if (q) *q = '\0';
    const char *exts[] = { ".tar.gz", ".tar.xz", ".tgz", ".tar" };
    for (int i = 0; i < 4; i++) {
        char *p = strstr(outName, exts[i]);
        if (p) { *p = '\0'; break; }
    }
    char *dash = strrchr(outName, '-');
    if (dash && isdigit((unsigned char)dash[1])) *dash = '\0';
}

static bool installArchivePackage(
    const char *pkgNameHint,
    const char *url,
    const char *installRoot,
    const char *expectedVersion,
    const char *expectedChecksum,
    bool forceReinstall,
    char *outPkgName,
    char *outVersion,
    char *outChecksum
) {
    if (!isSafeHttpUrl(url)) {
        logOut(LogFatal, "invalid url '%s'", url);
        return false;
    }
    if (!ensureDirRecursive(installRoot)) {
        logOut(LogFatal, "cannot create module directory '%s'", installRoot);
        return false;
    }

    if (!forceReinstall && pkgNameHint && pkgNameHint[0]) {
        char existingSe[PATH_MAX];
        snprintf(existingSe, sizeof(existingSe), "%s/%s/se.config.toml", installRoot, pkgNameHint);
        SeManifest existing;
        if (readSeManifest(existingSe, &existing)) {
            bool versionOk = !expectedVersion || !expectedVersion[0] ||
                             strcmp(existing.version, expectedVersion) == 0;
            if (versionOk) {
                strcpy(outPkgName, pkgNameHint);
                strcpy(outVersion, existing.version);
                outChecksum[0] = '\0';
                logOut(LogDebug, "using cached '%s' (%s)", pkgNameHint, existing.version);
                return true;
            }
        }
    }

    char tmpArchive[PATH_MAX];
    char tmpHeaders[PATH_MAX];
    char tmpStage[PATH_MAX];
    long long stamp = (long long)time(NULL);
    snprintf(tmpArchive, sizeof(tmpArchive), "%s/.spm_%lld.tar", installRoot, stamp);
    snprintf(tmpHeaders, sizeof(tmpHeaders), "%s/.spm_%lld.hdr", installRoot, stamp);
    snprintf(tmpStage, sizeof(tmpStage), "%s/.spm_stage_%lld", installRoot, stamp);

    if (!downloadWithHeaders(url, tmpArchive, tmpHeaders)) {
        remove(tmpArchive);
        remove(tmpHeaders);
        logOut(LogFatal, "failed downloading '%s'", url);
        return false;
    }

    if (!computeFileSha256(tmpArchive, outChecksum)) {
        remove(tmpArchive);
        remove(tmpHeaders);
        logOut(LogFatal, "checksum computation failed");
        return false;
    }

    char serverChecksum[80];
    parseResponseHeader(tmpHeaders, "X-Checksum-Sha256", serverChecksum, sizeof(serverChecksum));
    if (serverChecksum[0]) {
        char normalizedServer[80];
        if (strncmp(serverChecksum, "sha256:", 7) == 0) {
            strncpy(normalizedServer, serverChecksum, sizeof(normalizedServer) - 1);
            normalizedServer[sizeof(normalizedServer) - 1] = '\0';
        } else {
            snprintf(normalizedServer, sizeof(normalizedServer), "sha256:%s", serverChecksum);
        }
        if (strcmp(outChecksum, normalizedServer) != 0) {
            remove(tmpArchive);
            remove(tmpHeaders);
            logOut(LogFatal, "archive checksum mismatch against registry header");
            return false;
        }
    }

    if (expectedChecksum && expectedChecksum[0] && strcmp(outChecksum, expectedChecksum) != 0) {
        remove(tmpArchive);
        remove(tmpHeaders);
        logOut(LogFatal, "lockfile checksum mismatch for '%s'", url);
        return false;
    }

    bool stripTop = false;
    if (!inspectArchiveLayout(tmpArchive, &stripTop)) {
        remove(tmpArchive);
        remove(tmpHeaders);
        logOut(LogFatal, "archive validation failed for '%s'", url);
        return false;
    }

    removeDirRecursive(tmpStage);
    if (!ensureDirRecursive(tmpStage)) {
        remove(tmpArchive);
        remove(tmpHeaders);
        return false;
    }

    int tarRc;
    if (stripTop) {
        char *tarArgs[] = { "tar", "-xf", tmpArchive, "-C", tmpStage, "--strip-components=1", NULL };
        tarRc = runSubprocess(tarArgs, !shouldShowSubprocessOutput());
    } else {
        char *tarArgs[] = { "tar", "-xf", tmpArchive, "-C", tmpStage, NULL };
        tarRc = runSubprocess(tarArgs, !shouldShowSubprocessOutput());
    }
    remove(tmpArchive);
    remove(tmpHeaders);

    if (tarRc != 0) {
        removeDirRecursive(tmpStage);
        logOut(LogFatal, "failed extracting archive from '%s'", url);
        return false;
    }

    char stagedSe[PATH_MAX];
    snprintf(stagedSe, sizeof(stagedSe), "%s/se.config.toml", tmpStage);
    SeManifest man;
    if (!readSeManifest(stagedSe, &man)) {
        removeDirRecursive(tmpStage);
        logOut(LogFatal, "archive lacks se.config.toml");
        return false;
    }

    const char *finalName = (pkgNameHint && pkgNameHint[0]) ? pkgNameHint : man.name;
    if (!isIdentifierChars(finalName)) {
        removeDirRecursive(tmpStage);
        logOut(LogFatal, "invalid package name '%s'", finalName);
        return false;
    }

    if (expectedVersion && expectedVersion[0] && strcmp(man.version, expectedVersion) != 0) {
        removeDirRecursive(tmpStage);
        logOut(LogFatal, "requested version %s of '%s', got %s", expectedVersion, finalName, man.version);
        return false;
    }

    char finalDir[PATH_MAX];
    snprintf(finalDir, sizeof(finalDir), "%s/%s", installRoot, finalName);
    removeDirRecursive(finalDir);
    if (rename(tmpStage, finalDir) != 0) {
        bool copied = copyDirRecursive(tmpStage, finalDir);
        removeDirRecursive(tmpStage);
        if (!copied) {
            logOut(LogFatal, "failed placing package at '%s'", finalDir);
            return false;
        }
    }

    strcpy(outPkgName, finalName);
    strcpy(outVersion, man.version);
    return true;
}

static bool installLocalDiskPackage(
    const char *pkgNameHint,
    const char *sourceDir,
    const char *installRoot,
    const char *expectedVersion,
    bool forceReinstall,
    char *outPkgName,
    char *outVersion,
    char *outChecksum
) {
    char srcSe[PATH_MAX];
    snprintf(srcSe, sizeof(srcSe), "%s/se.config.toml", sourceDir);
    SeManifest man;
    if (!readSeManifest(srcSe, &man)) {
        logOut(LogFatal, "no se.config.toml found at '%s'", sourceDir);
        return false;
    }

    const char *finalName = (pkgNameHint && pkgNameHint[0]) ? pkgNameHint : man.name;
    if (!isIdentifierChars(finalName)) {
        logOut(LogFatal, "invalid package name '%s'", finalName);
        return false;
    }
    if (expectedVersion && expectedVersion[0] && strcmp(man.version, expectedVersion) != 0) {
        logOut(LogFatal, "requested version %s of '%s', local path has %s",
               expectedVersion, finalName, man.version);
        return false;
    }

    if (!ensureDirRecursive(installRoot)) return false;
    char finalDir[PATH_MAX];
    snprintf(finalDir, sizeof(finalDir), "%s/%s", installRoot, finalName);

    if (!forceReinstall) {
        char existingSe[PATH_MAX];
        snprintf(existingSe, sizeof(existingSe), "%s/se.config.toml", finalDir);
        SeManifest existing;
        if (readSeManifest(existingSe, &existing) && strcmp(existing.version, man.version) == 0) {
            strcpy(outPkgName, finalName);
            strcpy(outVersion, existing.version);
            computeDirSha256(finalDir, outChecksum);
            return true;
        }
    }

    removeDirRecursive(finalDir);
    if (!copyDirRecursive(sourceDir, finalDir)) {
        logOut(LogFatal, "failed copying local package from '%s'", sourceDir);
        return false;
    }
    strcpy(outPkgName, finalName);
    strcpy(outVersion, man.version);
    computeDirSha256(finalDir, outChecksum);
    return true;
}

static void buildSpiUrl(const char *registryBase, const char *pkgName, const char *version, char *outUrl, size_t maxLen) {
    size_t blen = strlen(registryBase);
    bool hasSlash = (blen > 0 && registryBase[blen - 1] == '/');
    if (version && version[0] && strcmp(version, "*") != 0 &&
        isdigit((unsigned char)version[0])) {
        snprintf(outUrl, maxLen, "%s%s%s?version=%s",
                 registryBase, hasSlash ? "" : "/", pkgName, version);
    } else {
        snprintf(outUrl, maxLen, "%s%s%s",
                 registryBase, hasSlash ? "" : "/", pkgName);
    }
}

static int cmdInit(void) {
    char projectName[128];
    char description[256];

    printf("project name: ");
    if (!fgets(projectName, sizeof(projectName), stdin)) return 1;
    trimNewline(projectName);
    if (!isIdentifierChars(projectName)) {
        logOut(LogFatal, "invalid project name '%s'", projectName);
        return 1;
    }

    printf("description: ");
    if (!fgets(description, sizeof(description), stdin)) return 1;
    trimNewline(description);

    ensureDirSingle("src");
    ensureDirSingle("src/SPPCache");
    ensureDirSingle("src/SPPOutput");
    ensureDirSingle("dependencies");

    FILE *toml = fopen("spm.config.toml", "w");
    if (!toml) {
        logOut(LogFatal, "failed creating spm.config.toml");
        return 1;
    }
    fprintf(toml,
        "[init]\n"
        "name = \"%s\"\n"
        "description = \"%s\"\n"
        "version = \"0.1.0\"\n"
        "libs = [\"m\"]\n\n"
        "[scripts]\n"
        "entry = \"src/main.spp\"\n\n"
        "[dependencies]\n\n"
        "[dev-dependencies]\n\n"
        "[local]\n",
        projectName, description);
    fclose(toml);

    FILE *mainSpp = fopen("src/main.spp", "w");
    if (!mainSpp) return 1;
    fprintf(mainSpp,
        "declare function Main() {\n"
        "    printf(\"Hello, World!\");\n"
        "    exit;\n"
        "}\n");
    fclose(mainSpp);

    FILE *gitignore = fopen(".gitignore", "w");
    if (gitignore) {
        fprintf(gitignore, "*.tmp\nSPPOutput/\nSPPCache/\ndependencies/\n");
        fclose(gitignore);
    }

    logOut(LogInfo, "initialized project '%s'", projectName);
    return 0;
}

static int cmdInstall(SpmConfig *cfg, int argc, char **argv) {
    const char *exactVersion = NULL;
    const char *localPath = NULL;
    const char *targetArg = NULL;
    bool isGlobal = false;
    bool forceReinstall = false;
    bool isDev = false;
    bool enforceLock = false;

    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "-g") == 0 || strcmp(argv[i], "--global") == 0) {
            isGlobal = true;
        } else if (strcmp(argv[i], "-f") == 0 || strcmp(argv[i], "--force") == 0) {
            forceReinstall = true;
        } else if (strcmp(argv[i], "-D") == 0 || strcmp(argv[i], "--dev") == 0) {
            isDev = true;
        } else if (strcmp(argv[i], "--lock") == 0) {
            enforceLock = true;
        } else if ((strcmp(argv[i], "-V") == 0 || strcmp(argv[i], "--version") == 0)) {
            if (i + 1 >= argc) {
                logOut(LogFatal, "missing value for %s", argv[i]);
                return 1;
            }
            exactVersion = argv[++i];
            if (!isSafeVersionStr(exactVersion)) {
                logOut(LogFatal, "invalid version '%s'", exactVersion);
                return 1;
            }
        } else if ((strcmp(argv[i], "-p") == 0 || strcmp(argv[i], "--path") == 0)) {
            if (i + 1 >= argc) {
                logOut(LogFatal, "missing directory for %s", argv[i]);
                return 1;
            }
            localPath = argv[++i];
        } else if (strcmp(argv[i], "--verbose") == 0 || strcmp(argv[i], "--quiet") == 0) {
            continue;
        } else if (argv[i][0] == '-' && (argv[i][1] == 'v' || argv[i][1] == 'q')) {
            continue;
        } else if (argv[i][0] == '-') {
            logOut(LogFatal, "unknown install flag '%s'", argv[i]);
            return 1;
        } else {
            targetArg = argv[i];
        }
    }

    char installRoot[PATH_MAX];
    if (isGlobal) {
        getGlobalModulesDir(installRoot, sizeof(installRoot));
    } else {
        snprintf(installRoot, sizeof(installRoot), "dependencies");
    }

    LockFile lock;
    bool hasLock = loadLockFile(&lock);
    if (!hasLock) lock.version = 1;

    if (enforceLock && !hasLock) {
        logOut(LogFatal, "--lock specified but spm.lock does not exist");
        return 1;
    }
    if (enforceLock && !verifyLockSync(cfg, &lock)) {
        logOut(LogFatal, "spm.lock is out of sync with spm.config.toml");
        return 1;
    }

    if (targetArg || localPath) {
        char pkgName[128] = "";
        char resolvedVer[64] = "";
        char checksum[80] = "";
        LockPackage lockEntry;
        memset(&lockEntry, 0, sizeof(lockEntry));

        if (localPath) {
            if (!installLocalDiskPackage(targetArg, localPath, installRoot, exactVersion,
                                         forceReinstall, pkgName, resolvedVer, checksum)) {
                return 1;
            }
            strcpy(lockEntry.type, "local");
            strncpy(lockEntry.source, localPath, sizeof(lockEntry.source) - 1);
            if (!isGlobal) {
                upsertConfigSectionKey(isDev ? "dev-dependencies" : "dependencies", pkgName, resolvedVer);
            }
        } else if (isUrlSpec(targetArg)) {
            const char *rawUrl = stripUrlPrefix(targetArg);
            char hintName[128];
            extractNameFromUrl(rawUrl, hintName, sizeof(hintName));
            if (!installArchivePackage(hintName[0] ? hintName : NULL, rawUrl, installRoot,
                                       exactVersion, NULL, forceReinstall,
                                       pkgName, resolvedVer, checksum)) {
                return 1;
            }
            strcpy(lockEntry.type, "url");
            strncpy(lockEntry.source, rawUrl, sizeof(lockEntry.source) - 1);
            if (!isGlobal) {
                char specBuf[300];
                snprintf(specBuf, sizeof(specBuf), "url:%s", rawUrl);
                upsertConfigSectionKey(isDev ? "dev-dependencies" : "dependencies", pkgName, specBuf);
            }
        } else {
            if (!isIdentifierChars(targetArg)) {
                logOut(LogFatal, "invalid package name '%s'", targetArg);
                return 1;
            }
            char stdSePath[PATH_MAX];
            char stdVer[64];
            if (!isGlobal && resolveStdPackagePath(targetArg, stdSePath, sizeof(stdSePath), stdVer, sizeof(stdVer))) {
                if (exactVersion && strcmp(stdVer, exactVersion) != 0) {
                    logOut(LogFatal, "std package '%s' is version %s, requested %s",
                           targetArg, stdVer, exactVersion);
                    return 1;
                }
                strcpy(pkgName, targetArg);
                strcpy(resolvedVer, stdVer);
                strcpy(lockEntry.type, "std");
                strncpy(lockEntry.source, stdSePath, sizeof(lockEntry.source) - 1);
                upsertConfigSectionKey(isDev ? "dev-dependencies" : "dependencies", pkgName, resolvedVer);
            } else {
                char spiUrl[512];
                buildSpiUrl(cfg->registryUrl, targetArg, exactVersion, spiUrl, sizeof(spiUrl));
                if (!installArchivePackage(targetArg, spiUrl, installRoot, exactVersion, NULL,
                                           forceReinstall, pkgName, resolvedVer, checksum)) {
                    return 1;
                }
                strcpy(lockEntry.type, "spi");
                buildSpiUrl(cfg->registryUrl, pkgName, resolvedVer, lockEntry.source, sizeof(lockEntry.source));
                if (!isGlobal) {
                    upsertConfigSectionKey(isDev ? "dev-dependencies" : "dependencies", pkgName, resolvedVer);
                }
            }
        }

        if (!isGlobal) {
            strcpy(lockEntry.name, pkgName);
            strcpy(lockEntry.version, resolvedVer);
            strcpy(lockEntry.checksum, checksum);
            upsertLockPackage(&lock, &lockEntry);
            writeLockFile(&lock);
            logOut(LogInfo, "installed '%s' (%s) to dependencies/%s", pkgName, resolvedVer, pkgName);
        } else {
            logOut(LogInfo, "installed '%s' (%s) globally to %s/%s", pkgName, resolvedVer, installRoot, pkgName);
        }
        return 0;
    }

    LockFile nextLock;
    memset(&nextLock, 0, sizeof(nextLock));
    nextLock.version = 1;

    const ConfigPair *groups[2] = { cfg->deps, cfg->devDeps };
    int counts[2] = { cfg->depCount, cfg->devDepCount };

    for (int g = 0; g < 2; g++) {
        for (int i = 0; i < counts[g]; i++) {
            const char *depName = groups[g][i].key;
            const char *spec = groups[g][i].value;
            if (!isIdentifierChars(depName)) {
                logOut(LogFatal, "invalid dependency name '%s'", depName);
                return 1;
            }
            const LockPackage *locked = hasLock ? findLockPackage(&lock, depName) : NULL;
            const char *expectedVer = (enforceLock && locked) ? locked->version : NULL;
            const char *expectedSum = (enforceLock && locked) ? locked->checksum : NULL;

            LockPackage entry;
            memset(&entry, 0, sizeof(entry));
            strcpy(entry.name, depName);

            if (isUrlSpec(spec)) {
                const char *rawUrl = stripUrlPrefix(spec);
                char outName[128], outVer[64], outSum[80];
                if (!installArchivePackage(depName, rawUrl, installRoot, expectedVer, expectedSum,
                                           forceReinstall, outName, outVer, outSum)) {
                    return 1;
                }
                strcpy(entry.type, "url");
                strcpy(entry.version, outVer);
                strncpy(entry.source, rawUrl, sizeof(entry.source) - 1);
                strcpy(entry.checksum, outSum[0] ? outSum : (locked ? locked->checksum : ""));
            } else {
                char stdSePath[PATH_MAX];
                char stdVer[64];
                if (resolveStdPackagePath(depName, stdSePath, sizeof(stdSePath), stdVer, sizeof(stdVer))) {
                    if (!matchesConstraint(stdVer, spec)) {
                        logOut(LogFatal, "version mismatch for '%s': installed %s, required %s",
                               depName, stdVer, spec);
                        return 1;
                    }
                    strcpy(entry.type, "std");
                    strcpy(entry.version, stdVer);
                    strncpy(entry.source, stdSePath, sizeof(entry.source) - 1);
                    logOut(LogInfo, "resolved std '%s' (%s)", depName, stdVer);
                } else {
                    const char *reqVer = expectedVer ? expectedVer : spec;
                    char spiUrl[512];
                    buildSpiUrl(cfg->registryUrl, depName, reqVer, spiUrl, sizeof(spiUrl));
                    char outName[128], outVer[64], outSum[80];
                    if (!installArchivePackage(depName, spiUrl, installRoot, expectedVer, expectedSum,
                                               forceReinstall, outName, outVer, outSum)) {
                        return 1;
                    }
                    if (!matchesConstraint(outVer, spec)) {
                        logOut(LogFatal, "version mismatch for '%s': got %s, required %s",
                               depName, outVer, spec);
                        return 1;
                    }
                    strcpy(entry.type, "spi");
                    strcpy(entry.version, outVer);
                    buildSpiUrl(cfg->registryUrl, depName, outVer, entry.source, sizeof(entry.source));
                    strcpy(entry.checksum, outSum[0] ? outSum : (locked ? locked->checksum : ""));
                    logOut(LogInfo, "installed '%s' (%s)", depName, outVer);
                }
            }
            upsertLockPackage(&nextLock, &entry);
        }
    }

    if (!enforceLock) {
        if (!writeLockFile(&nextLock)) {
            logOut(LogFatal, "failed writing spm.lock");
            return 1;
        }
        logOut(LogInfo, "wrote spm.lock");
    }
    return 0;
}

static int cmdUpdate(SpmConfig *cfg) {
    char *fakeArgv[] = { "spm", "install", "--force", NULL };
    return cmdInstall(cfg, 3, fakeArgv);
}

static void getCredentialsPath(char *outPath, size_t maxLen) {
#ifdef _WIN32
    const char *localApp = getenv("LOCALAPPDATA");
    snprintf(outPath, maxLen, "%s\\spp\\credentials", localApp ? localApp : ".");
#else
    const char *home = getenv("HOME");
    snprintf(outPath, maxLen, "%s/.spp/credentials", home ? home : ".");
#endif
}

static bool loadSavedToken(char *outToken, size_t maxLen) {
    outToken[0] = '\0';
    char credPath[PATH_MAX];
    getCredentialsPath(credPath, sizeof(credPath));
    FILE *f = fopen(credPath, "r");
    if (!f) return false;
    char line[1024];
    long long expiresAt = 0;
    while (fgets(line, sizeof(line), f)) {
        trimNewline(line);
        if (strncmp(line, "token=", 6) == 0) {
            strncpy(outToken, line + 6, maxLen - 1);
            outToken[maxLen - 1] = '\0';
        } else if (strncmp(line, "expiresAt=", 10) == 0) {
            expiresAt = atoll(line + 10);
        }
    }
    fclose(f);
    if (outToken[0] == '\0') return false;
    if (expiresAt > 0 && (long long)time(NULL) >= expiresAt) {
        outToken[0] = '\0';
        return false;
    }
    return true;
}

static bool saveToken(const char *token, long long expiresAt) {
    char credPath[PATH_MAX];
    getCredentialsPath(credPath, sizeof(credPath));
    char dirCopy[PATH_MAX];
    strncpy(dirCopy, credPath, sizeof(dirCopy) - 1);
    dirCopy[sizeof(dirCopy) - 1] = '\0';
    char *sep = strrchr(dirCopy, '/');
    char *bsep = strrchr(dirCopy, '\\');
    if (bsep && (!sep || bsep > sep)) sep = bsep;
    if (sep) {
        *sep = '\0';
        ensureDirRecursive(dirCopy);
    }
    FILE *f = fopen(credPath, "w");
    if (!f) return false;
    fprintf(f, "token=%s\nexpiresAt=%lld\n", token, expiresAt);
    fclose(f);
#ifndef _WIN32
    chmod(credPath, 0600);
#endif
    return true;
}

static void readSecretPrompt(const char *prompt, char *outBuf, size_t maxLen) {
    printf("%s", prompt);
    fflush(stdout);
#ifdef _WIN32
    HANDLE hIn = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    bool hasConsole = GetConsoleMode(hIn, &mode) != 0;
    if (hasConsole) SetConsoleMode(hIn, mode & ~ENABLE_ECHO_INPUT);
    if (!fgets(outBuf, (int)maxLen, stdin)) outBuf[0] = '\0';
    if (hasConsole) {
        SetConsoleMode(hIn, mode);
        printf("\n");
    }
#else
    struct termios oldTerm, newTerm;
    bool isTty = isatty(STDIN_FILENO) != 0;
    if (isTty && tcgetattr(STDIN_FILENO, &oldTerm) == 0) {
        newTerm = oldTerm;
        newTerm.c_lflag &= ~(tcflag_t)ECHO;
        tcsetattr(STDIN_FILENO, TCSANOW, &newTerm);
    }
    if (!fgets(outBuf, (int)maxLen, stdin)) outBuf[0] = '\0';
    if (isTty) {
        tcsetattr(STDIN_FILENO, TCSANOW, &oldTerm);
        printf("\n");
    }
#endif
    trimNewline(outBuf);
}

static bool extractJsonStringField(const char *json, const char *field, char *outVal, size_t maxLen) {
    char pattern[128];
    snprintf(pattern, sizeof(pattern), "\"%s\"", field);
    const char *p = strstr(json, pattern);
    if (!p) return false;
    p += strlen(pattern);
    while (*p == ' ' || *p == '\t' || *p == ':') p++;
    if (*p != '"') return false;
    p++;
    size_t idx = 0;
    while (*p && *p != '"' && idx + 1 < maxLen) {
        outVal[idx++] = *p++;
    }
    outVal[idx] = '\0';
    return idx > 0;
}

static long long extractJsonLongField(const char *json, const char *field) {
    char pattern[128];
    snprintf(pattern, sizeof(pattern), "\"%s\"", field);
    const char *p = strstr(json, pattern);
    if (!p) return 0;
    p += strlen(pattern);
    while (*p == ' ' || *p == '\t' || *p == ':') p++;
    return atoll(p);
}

static void getPushSiteBase(const SpmConfig *cfg, char *outBase, size_t maxLen) {
    const char *envUrl = getenv("SPI_PUSH_URL");
    if (envUrl && isSafeHttpUrl(envUrl)) {
        strncpy(outBase, envUrl, maxLen - 1);
        outBase[maxLen - 1] = '\0';
        return;
    }
    if (strcmp(cfg->registryUrl, "https://get.spp.fdsworks.dpdns.org") != 0 &&
        isSafeHttpUrl(cfg->registryUrl)) {
        strncpy(outBase, cfg->registryUrl, maxLen - 1);
        outBase[maxLen - 1] = '\0';
        return;
    }
    snprintf(outBase, maxLen, "https://spp.fdsworks.dpdns.org");
}

static bool performLogin(const char *siteBase, char *outToken, size_t tokenMax) {
    char password[256] = "";
    const char *envPass = getenv("SPI_ADMIN_PASSWORD");
    if (envPass && envPass[0]) {
        strncpy(password, envPass, sizeof(password) - 1);
    } else {
        readSecretPrompt("spi admin password: ", password, sizeof(password));
    }
    if (password[0] == '\0') {
        logOut(LogFatal, "empty password");
        return false;
    }

    char loginUrl[512];
    size_t blen = strlen(siteBase);
    snprintf(loginUrl, sizeof(loginUrl), "%s%slogin", siteBase, (blen > 0 && siteBase[blen - 1] == '/') ? "" : "/");

    char bodyFile[PATH_MAX];
    char respFile[PATH_MAX];
    snprintf(bodyFile, sizeof(bodyFile), ".spm_login_req.tmp");
    snprintf(respFile, sizeof(respFile), ".spm_login_res.tmp");

    FILE *bf = fopen(bodyFile, "w");
    if (!bf) return false;
    fputs("{\"password\":\"", bf);
    for (size_t i = 0; password[i]; i++) {
        if (password[i] == '"' || password[i] == '\\') fputc('\\', bf);
        fputc(password[i], bf);
    }
    fputs("\"}", bf);
    fclose(bf);
    memset(password, 0, sizeof(password));

    char dataArg[PATH_MAX + 4];
    snprintf(dataArg, sizeof(dataArg), "@%s", bodyFile);

    char *curlArgs[] = {
        "curl",
        "-f",
        "-sS",
        "-X",
        "POST",
        "-H",
        "Content-Type: application/json",
        "--data-binary",
        dataArg,
        "-o",
        respFile,
        loginUrl,
        NULL
    };
    int rc = runSubprocess(curlArgs, !shouldShowSubprocessOutput());
    remove(bodyFile);
    if (rc != 0) {
        remove(respFile);
        logOut(LogFatal, "login failed");
        return false;
    }

    FILE *rf = fopen(respFile, "r");
    char respBuf[2048] = "";
    if (rf) {
        size_t nr = fread(respBuf, 1, sizeof(respBuf) - 1, rf);
        respBuf[nr] = '\0';
        fclose(rf);
    }
    remove(respFile);

    if (!extractJsonStringField(respBuf, "token", outToken, tokenMax)) {
        logOut(LogFatal, "invalid login response from registry");
        return false;
    }
    long long exp = extractJsonLongField(respBuf, "expiresAt");
    if (!saveToken(outToken, exp)) {
        logOut(LogWarn, "could not persist credentials to disk");
    }
    logOut(LogInfo, "logged in to %s", siteBase);
    return true;
}

static int cmdLogin(SpmConfig *cfg) {
    char siteBase[512];
    getPushSiteBase(cfg, siteBase, sizeof(siteBase));
    char token[1024];
    return performLogin(siteBase, token, sizeof(token)) ? 0 : 1;
}

static int cmdPack(void) {
    SeManifest man;
    if (!readSeManifest("se.config.toml", &man)) {
        logOut(LogFatal, "se.config.toml required in current directory to pack");
        return 1;
    }
    if (!isIdentifierChars(man.name) || !isSafeVersionStr(man.version) ||
        !isSafeRelativeFile(man.header) || man.sourceCount == 0) {
        logOut(LogFatal, "invalid package metadata in se.config.toml");
        return 1;
    }
    for (int i = 0; i < man.sourceCount; i++) {
        if (!isSafeRelativeFile(man.sources[i])) {
            logOut(LogFatal, "unsafe source path '%s' in se.config.toml", man.sources[i]);
            return 1;
        }
    }

    char archiveName[256];
    snprintf(archiveName, sizeof(archiveName), "%s-%s.tar.gz", man.name, man.version);
    ArgList tarArgs = { NULL, 0, 0 };
    argListPush(&tarArgs, "tar");
    argListPush(&tarArgs, "-czf");
    argListPush(&tarArgs, archiveName);
    argListPush(&tarArgs, "se.config.toml");
    argListPush(&tarArgs, man.header);
    for (int i = 0; i < man.sourceCount; i++) {
        argListPush(&tarArgs, man.sources[i]);
    }
    int rc = runSubprocess(tarArgs.items, !shouldShowSubprocessOutput());
    argListFree(&tarArgs);
    if (rc != 0) {
        logOut(LogFatal, "failed creating archive '%s'", archiveName);
        return 1;
    }
    logOut(LogInfo, "packed '%s'", archiveName);
    return 0;
}

static int cmdPush(SpmConfig *cfg) {
    SeManifest man;
    if (!readSeManifest("se.config.toml", &man)) {
        logOut(LogFatal, "se.config.toml required in current directory to push");
        return 1;
    }
    if (cfg->devDepCount > 0) {
        logOut(LogDebug, "excluding [dev-dependencies] from push");
    }
    if (cmdPack() != 0) return 1;

    char archiveName[256];
    snprintf(archiveName, sizeof(archiveName), "%s-%s.tar.gz", man.name, man.version);

    char checksum[80];
    if (!computeFileSha256(archiveName, checksum)) {
        remove(archiveName);
        logOut(LogFatal, "failed hashing '%s'", archiveName);
        return 1;
    }

    char siteBase[512];
    getPushSiteBase(cfg, siteBase, sizeof(siteBase));
    char token[1024] = "";
    if (!loadSavedToken(token, sizeof(token))) {
        if (!performLogin(siteBase, token, sizeof(token))) {
            remove(archiveName);
            return 1;
        }
    }

    char pushUrl[640];
    size_t blen = strlen(siteBase);
    snprintf(pushUrl, sizeof(pushUrl), "%s%spush?name=%s&version=%s",
             siteBase, (blen > 0 && siteBase[blen - 1] == '/') ? "" : "/",
             man.name, man.version);

    for (int attempt = 0; attempt < 2; attempt++) {
        char authHeader[1100];
        char sumHeader[128];
        char codeOut[64] = "";
        snprintf(authHeader, sizeof(authHeader), "Authorization: Bearer %s", token);
        snprintf(sumHeader, sizeof(sumHeader), "X-Checksum-Sha256: %s", checksum + 7);

        char *curlArgs[] = {
            "curl",
            "-sS",
            "-X",
            "POST",
            "-H",
            authHeader,
            "-H",
            sumHeader,
            "-H",
            "Content-Type: application/gzip",
            "--data-binary",
            NULL,
            "-w",
            "%{http_code}",
            "-o",
            ".spm_push_res.tmp",
            pushUrl,
            NULL
        };
        char fileArg[300];
        snprintf(fileArg, sizeof(fileArg), "@%s", archiveName);
        curlArgs[11] = fileArg;

        int rc = runSubprocessCapture(curlArgs, codeOut, sizeof(codeOut));
        trimNewline(codeOut);
        int httpCode = atoi(codeOut);

        if (rc == 0 && (httpCode == 200 || httpCode == 201)) {
            remove(".spm_push_res.tmp");
            remove(archiveName);
            logOut(LogInfo, "pushed '%s' (%s) %s", man.name, man.version, checksum);
            return 0;
        }
        if (httpCode == 401 && attempt == 0) {
            remove(".spm_push_res.tmp");
            logOut(LogWarn, "saved session expired, re-authenticating");
            if (!performLogin(siteBase, token, sizeof(token))) {
                remove(archiveName);
                return 1;
            }
            continue;
        }
        remove(".spm_push_res.tmp");
        remove(archiveName);
        logOut(LogFatal, "push failed with http status %d", httpCode);
        return 1;
    }
    remove(archiveName);
    return 1;
}

static void clearDirectoryContents(const char *dirPath) {
#ifdef _WIN32
    char pattern[512];
    snprintf(pattern, sizeof(pattern), "%s\\*", dirPath);
    WIN32_FIND_DATAA ffd;
    HANDLE hFind = FindFirstFileA(pattern, &ffd);
    if (hFind == INVALID_HANDLE_VALUE) return;
    char fullPath[512];
    do {
        if (strcmp(ffd.cFileName, ".") == 0 || strcmp(ffd.cFileName, "..") == 0) continue;
        snprintf(fullPath, sizeof(fullPath), "%s\\%s", dirPath, ffd.cFileName);
        remove(fullPath);
    } while (FindNextFileA(hFind, &ffd));
    FindClose(hFind);
#else
    DIR *dir = opendir(dirPath);
    if (!dir) return;
    struct dirent *entry;
    char fullPath[512];
    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) continue;
        snprintf(fullPath, sizeof(fullPath), "%s/%s", dirPath, entry->d_name);
        remove(fullPath);
    }
    closedir(dir);
#endif
}

static int cmdClean(void) {
    clearDirectoryContents("src/SPPCache");
    clearDirectoryContents("src/SPPOutput");
    logOut(LogInfo, "cleaned src/SPPCache and src/SPPOutput");
    return 0;
}

static void printCommandArgs(char *const argv[]) {
    if (effectiveLogLevel() < LogInfo) return;
    printf("info:");
    for (int i = 0; argv[i]; i++) printf(" %s", argv[i]);
    printf("\n");
}

typedef struct {
    char names[SpmMaxEntries * 2][64];
    char paths[SpmMaxEntries * 2][PATH_MAX];
    int pkgCount;
    char libs[SpmMaxEntries][64];
    int libCount;
} ResolvedGraph;

static bool graphHasPackage(const ResolvedGraph *graph, const char *name) {
    for (int i = 0; i < graph->pkgCount; i++) {
        if (strcmp(graph->names[i], name) == 0) return true;
    }
    return false;
}

static void graphAddLib(ResolvedGraph *graph, const char *libName) {
    if (!isIdentifierChars(libName)) return;
    for (int i = 0; i < graph->libCount; i++) {
        if (strcmp(graph->libs[i], libName) == 0) return;
    }
    if (graph->libCount < SpmMaxEntries) {
        strncpy(graph->libs[graph->libCount++], libName, 63);
    }
}

static void graphCollectPackage(ResolvedGraph *graph, const SpmConfig *cfg, const char *pkgName, const char *explicitSePath) {
    if (!isIdentifierChars(pkgName) || graphHasPackage(graph, pkgName)) return;
    if (graph->pkgCount >= SpmMaxEntries * 2) return;

    char sePath[PATH_MAX] = "";
    if (explicitSePath && explicitSePath[0]) {
        struct stat st;
        if (stat(explicitSePath, &st) == 0 && S_ISDIR(st.st_mode)) {
            snprintf(sePath, sizeof(sePath), "%s/se.config.toml", explicitSePath);
        } else {
            strncpy(sePath, explicitSePath, sizeof(sePath) - 1);
        }
    } else {
        for (int i = 0; i < cfg->localCount; i++) {
            if (strcmp(cfg->locals[i].key, pkgName) == 0) {
                struct stat st;
                if (stat(cfg->locals[i].value, &st) == 0 && S_ISDIR(st.st_mode)) {
                    snprintf(sePath, sizeof(sePath), "%s/se.config.toml", cfg->locals[i].value);
                } else {
                    strncpy(sePath, cfg->locals[i].value, sizeof(sePath) - 1);
                }
                break;
            }
        }
        if (!sePath[0]) {
            char verBuf[64];
            if (!resolveInstalledModulePath(pkgName, sePath, sizeof(sePath), verBuf, sizeof(verBuf))) {
                resolveStdPackagePath(pkgName, sePath, sizeof(sePath), verBuf, sizeof(verBuf));
            }
        }
    }

    if (!sePath[0]) return;
    SeManifest man;
    if (!readSeManifest(sePath, &man)) return;

    int idx = graph->pkgCount++;
    strncpy(graph->names[idx], pkgName, 63);
    strncpy(graph->paths[idx], sePath, PATH_MAX - 1);

    for (int i = 0; i < man.libCount; i++) {
        graphAddLib(graph, man.libs[i]);
    }
    for (int i = 0; i < man.depCount; i++) {
        graphCollectPackage(graph, cfg, man.deps[i].key, NULL);
    }
}

static int buildTarget(SpmConfig *cfg, const char *targetPath, const char *outputName, int extraArgc, char **extraArgv, bool quiet, bool useSanitize) {
    if (!isIdentifierChars(outputName)) {
        logOut(LogFatal, "invalid build output name '%s'", outputName);
        return 1;
    }
    ensureDirSingle("src");
    ensureDirSingle("src/SPPCache");
    ensureDirSingle("src/SPPOutput");

    ResolvedGraph graph;
    memset(&graph, 0, sizeof(graph));
    for (int i = 0; i < cfg->libCount; i++) graphAddLib(&graph, cfg->libs[i]);
    for (int i = 0; i < cfg->localCount; i++) graphCollectPackage(&graph, cfg, cfg->locals[i].key, cfg->locals[i].value);
    for (int i = 0; i < cfg->depCount; i++) graphCollectPackage(&graph, cfg, cfg->deps[i].key, NULL);
    for (int i = 0; i < cfg->devDepCount; i++) graphCollectPackage(&graph, cfg, cfg->devDeps[i].key, NULL);

    char cArtifact[512];
    char binArtifact[512];
    snprintf(cArtifact, sizeof(cArtifact), "src/SPPCache/%s.c", outputName);
#ifdef _WIN32
    snprintf(binArtifact, sizeof(binArtifact), "src/SPPOutput/%s.exe", outputName);
#else
    snprintf(binArtifact, sizeof(binArtifact), "src/SPPOutput/%s", outputName);
#endif

    ArgList sppcArgs = { NULL, 0, 0 };
    argListPush(&sppcArgs, "sppc");
    argListPush(&sppcArgs, targetPath);
    argListPush(&sppcArgs, "--emit-c");
    argListPush(&sppcArgs, cArtifact);
    argListPush(&sppcArgs, "--keep-c");

    for (int i = 0; i < graph.pkgCount; i++) {
        char pkgArg[PATH_MAX + 80];
        snprintf(pkgArg, sizeof(pkgArg), "%s=%s", graph.names[i], graph.paths[i]);
        argListPush(&sppcArgs, "--pkg");
        argListPush(&sppcArgs, pkgArg);
    }
    for (int i = 0; i < extraArgc; i++) {
        if (strcmp(extraArgv[i], "-v") == 0 || strcmp(extraArgv[i], "-vv") == 0 ||
            strcmp(extraArgv[i], "-vvv") == 0 || strcmp(extraArgv[i], "--verbose") == 0 ||
            strcmp(extraArgv[i], "-q") == 0 || strcmp(extraArgv[i], "-qq") == 0 ||
            strcmp(extraArgv[i], "-qqq") == 0 || strcmp(extraArgv[i], "--quiet") == 0) {
            continue;
        }
        argListPush(&sppcArgs, extraArgv[i]);
    }

    if (!quiet) printCommandArgs(sppcArgs.items);
    int rc = runSubprocess(sppcArgs.items, quiet || (effectiveLogLevel() < LogInfo));
    argListFree(&sppcArgs);
    if (rc != 0) return 1;

    ArgList gccArgs = { NULL, 0, 0 };
    argListPush(&gccArgs, "gcc");
    argListPush(&gccArgs, "-std=c99");
    argListPush(&gccArgs, "-O2");
    if (useSanitize) {
        argListPush(&gccArgs, "-fsanitize=address,undefined");
        argListPush(&gccArgs, "-g");
    }
    argListPush(&gccArgs, cArtifact);
    argListPush(&gccArgs, "-o");
    argListPush(&gccArgs, binArtifact);
    for (int i = 0; i < graph.libCount; i++) {
        char libFlag[128];
        snprintf(libFlag, sizeof(libFlag), "-l%s", graph.libs[i]);
        argListPush(&gccArgs, libFlag);
    }

    if (!quiet) printCommandArgs(gccArgs.items);
    rc = runSubprocess(gccArgs.items, quiet || (effectiveLogLevel() < LogInfo));
    argListFree(&gccArgs);
    if (rc != 0) return 1;

    if (!quiet) logOut(LogInfo, "built '%s'", binArtifact);
    return 0;
}

static long long nowMillis(void) {
#ifdef _WIN32
    LARGE_INTEGER freq, counter;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&counter);
    long long sec = counter.QuadPart / freq.QuadPart;
    long long rem = counter.QuadPart % freq.QuadPart;
    return sec * 1000LL + (rem * 1000LL) / freq.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000L);
#endif
}

static int compareStrings(const void *a, const void *b) {
    return strcmp(*(const char**)a, *(const char**)b);
}

static bool hasSppExtension(const char *name) {
    size_t len = strlen(name);
    if (len < 4) return false;
    return strcmp(name + len - 4, ".spp") == 0;
}

static bool isNegativeTest(const char *filePath) {
    const char *slash = strrchr(filePath, '/');
    const char *bslash = strrchr(filePath, '\\');
    const char *base = (bslash && (!slash || bslash > slash)) ? bslash + 1 : (slash ? slash + 1 : filePath);
    if (strncmp(base, "fail_", 5) == 0) return true;

    FILE *f = fopen(filePath, "r");
    if (!f) return false;
    char firstLine[256] = "";
    if (fgets(firstLine, sizeof(firstLine), f)) {
        fclose(f);
        return strstr(firstLine, "@expect-error") != NULL;
    }
    fclose(f);
    return false;
}

static int cmdTest(SpmConfig *cfg, int argc, char **argv) {
    const char *testTarget = "tests";
    int extraStart = 2;
    bool useSanitize = false;

    if (argc >= 3 && argv[2][0] != '-') {
        testTarget = argv[2];
        extraStart = 3;
    }
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--sanitize") == 0) useSanitize = true;
    }

    char **testFiles = NULL;
    int testCount = 0;

    struct stat st;
    if (stat(testTarget, &st) != 0) {
        logOut(LogFatal, "test target '%s' does not exist", testTarget);
        return 1;
    }

    if (S_ISREG(st.st_mode)) {
        testFiles = malloc(sizeof(char*));
        testFiles[testCount++] = strdup(testTarget);
    } else if (S_ISDIR(st.st_mode)) {
#ifdef _WIN32
        char pattern[512];
        snprintf(pattern, sizeof(pattern), "%s\\*.spp", testTarget);
        WIN32_FIND_DATAA ffd;
        HANDLE hFind = FindFirstFileA(pattern, &ffd);
        if (hFind != INVALID_HANDLE_VALUE) {
            do {
                if (!(ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && hasSppExtension(ffd.cFileName)) {
                    char fullPath[512];
                    snprintf(fullPath, sizeof(fullPath), "%s/%s", testTarget, ffd.cFileName);
                    testFiles = realloc(testFiles, (size_t)(testCount + 1) * sizeof(char*));
                    testFiles[testCount++] = strdup(fullPath);
                }
            } while (FindNextFileA(hFind, &ffd));
            FindClose(hFind);
        }
#else
        DIR *dir = opendir(testTarget);
        if (!dir) return 1;
        struct dirent *entry;
        while ((entry = readdir(dir)) != NULL) {
            if (hasSppExtension(entry->d_name)) {
                char fullPath[512];
                snprintf(fullPath, sizeof(fullPath), "%s/%s", testTarget, entry->d_name);
                testFiles = realloc(testFiles, (size_t)(testCount + 1) * sizeof(char*));
                testFiles[testCount++] = strdup(fullPath);
            }
        }
        closedir(dir);
#endif
        if (testCount > 1) qsort(testFiles, (size_t)testCount, sizeof(char*), compareStrings);
    }

    if (testCount == 0) {
        logOut(LogWarn, "no .spp test files found in '%s'", testTarget);
        return 0;
    }

    int passed = 0;
    int failed = 0;
    int extraArgc = argc > extraStart ? argc - extraStart : 0;
    char **extraArgv = argc > extraStart ? argv + extraStart : NULL;

    for (int i = 0; i < testCount; i++) {
        long long t0 = nowMillis();

        if (isNegativeTest(testFiles[i])) {
            char *checkArgs[] = { "sppc", testFiles[i], "--check", NULL };
            int rc = runSubprocess(checkArgs, true);
            long long elapsed = nowMillis() - t0;
            if (rc != 0) {
                logOut(LogInfo, "%s - PASS (expected error, %lldms)", testFiles[i], elapsed);
                passed++;
            } else {
                logOut(LogError, "%s - FAIL (expected compile error, but succeeded, %lldms)", testFiles[i], elapsed);
                failed++;
            }
        } else {
            char outName[64];
            snprintf(outName, sizeof(outName), "testRunner_%d", i);
            if (buildTarget(cfg, testFiles[i], outName, extraArgc, extraArgv, true, useSanitize) != 0) {
                logOut(LogError, "%s - BUILD FAIL", testFiles[i]);
                failed++;
            } else {
                char runBin[256];
#ifdef _WIN32
                snprintf(runBin, sizeof(runBin), "src/SPPOutput/%s.exe", outName);
#else
                snprintf(runBin, sizeof(runBin), "./src/SPPOutput/%s", outName);
#endif
                char *runArgs[] = { runBin, NULL };
                int rc = runSubprocess(runArgs, true);
                long long elapsed = nowMillis() - t0;
                if (rc == 0) {
                    logOut(LogInfo, "%s - PASS (%lldms)", testFiles[i], elapsed);
                    passed++;
                } else {
                    logOut(LogError, "%s - FAIL (exit %d, %lldms)", testFiles[i], rc, elapsed);
                    failed++;
                }
            }
        }
        free(testFiles[i]);
    }
    free(testFiles);

    logOut(LogInfo, "test summary: %d passed, %d failed", passed, failed);
    return failed == 0 ? 0 : 1;
}

static bool scanVerbosityFlags(int argc, char **argv) {
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--verbose") == 0) {
            globalVerbosity++;
        } else if (strcmp(argv[i], "--quiet") == 0) {
            globalQuietness++;
        } else if (argv[i][0] == '-' && argv[i][1] == 'v') {
            bool allV = true;
            int count = 0;
            for (int j = 1; argv[i][j]; j++) {
                if (argv[i][j] != 'v') { allV = false; break; }
                count++;
            }
            if (allV) globalVerbosity += count;
        } else if (argv[i][0] == '-' && argv[i][1] == 'q') {
            bool allQ = true;
            int count = 0;
            for (int j = 1; argv[i][j]; j++) {
                if (argv[i][j] != 'q') { allQ = false; break; }
                count++;
            }
            if (allQ) globalQuietness += count;
        }
    }
    if (globalVerbosity > 3) globalVerbosity = 3;
    if (globalQuietness > 3) globalQuietness = 3;
    if (globalVerbosity > 0 && globalQuietness > 0) {
        fprintf(stderr, "fatal: -q and -v cannot be used together\n");
        return false;
    }
    return true;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: spm <init|install|update|login|push|pack|build|run|test|clean|-v> [args]\n");
        return 1;
    }

    if (argc == 2 && (strcmp(argv[1], "--version") == 0 || strcmp(argv[1], "-v") == 0)) {
        printf("spm v1.0.0\n");
        return 0;
    }

    if (!scanVerbosityFlags(argc, argv)) return 1;

    if (strcmp(argv[1], "init") == 0) return cmdInit();
    if (strcmp(argv[1], "pack") == 0) return cmdPack();
    if (strcmp(argv[1], "clean") == 0) return cmdClean();

    if (strcmp(argv[1], "login") == 0) {
        SpmConfig cfg;
        loadSpmConfig(&cfg, false);
        return cmdLogin(&cfg);
    }

    if (strcmp(argv[1], "push") == 0) {
        SpmConfig cfg;
        loadSpmConfig(&cfg, false);
        return cmdPush(&cfg);
    }

    if (strcmp(argv[1], "test") == 0) {
        SpmConfig cfg;
        loadSpmConfig(&cfg, false);
        return cmdTest(&cfg, argc, argv);
    }

    SpmConfig cfg;
    if (!loadSpmConfig(&cfg, true)) return 1;

    if (strcmp(argv[1], "install") == 0) return cmdInstall(&cfg, argc, argv);
    if (strcmp(argv[1], "update") == 0) return cmdUpdate(&cfg);

    if (strcmp(argv[1], "build") == 0) {
        const char *entryPath = "src/main.spp";
        for (int i = 0; i < cfg.scriptCount; i++) {
            if (strcmp(cfg.scripts[i].key, "entry") == 0) {
                entryPath = cfg.scripts[i].value;
                break;
            }
        }
        return buildTarget(&cfg, entryPath, cfg.name, argc - 2, argv + 2, false, false);
    }

    if (strcmp(argv[1], "run") == 0) {
        const char *scriptKey = (argc >= 3 && argv[2][0] != '-') ? argv[2] : "entry";
        if (!isIdentifierChars(scriptKey)) {
            logOut(LogFatal, "invalid script name '%s'", scriptKey);
            return 1;
        }
        const char *scriptPath = NULL;
        for (int i = 0; i < cfg.scriptCount; i++) {
            if (strcmp(cfg.scripts[i].key, scriptKey) == 0) {
                scriptPath = cfg.scripts[i].value;
                break;
            }
        }
        if (!scriptPath) {
            logOut(LogFatal, "script '%s' not defined in [scripts]", scriptKey);
            return 1;
        }
        int extraStart = (argc >= 3 && argv[2][0] != '-') ? 3 : 2;
        if (buildTarget(&cfg, scriptPath, scriptKey, argc - extraStart, argv + extraStart, false, false) != 0) {
            return 1;
        }
        char runBin[256];
#ifdef _WIN32
        snprintf(runBin, sizeof(runBin), "src/SPPOutput/%s.exe", scriptKey);
#else
        snprintf(runBin, sizeof(runBin), "./src/SPPOutput/%s", scriptKey);
#endif
        char *runArgs[] = { runBin, NULL };
        return runSubprocess(runArgs, false);
    }

    logOut(LogFatal, "unknown command '%s'", argv[1]);
    return 1;
}