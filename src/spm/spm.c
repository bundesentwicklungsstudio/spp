/*
(C) 2026 github.com/f35clt2 @ FDS
This program is licensed under AGPLv3 terms
SPDX-License-Identifier: AGPL-3.0-only
*/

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
#include <limits.h>
#include <stdbool.h>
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
#include <unistd.h>
#endif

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
    #define SPM_PUSH(ch) do { \
        if (*len + 2 >= *cap) { *cap *= 2; char *g = realloc(*buf, *cap); if (!g) exit(1); *buf = g; } \
        (*buf)[(*len)++] = (ch); \
    } while (0)
    if (!needQuotes) {
        for (const char *p = arg; *p; p++) SPM_PUSH(*p);
        (*buf)[*len] = '\0';
        return;
    }
    SPM_PUSH('"');
    const char *p = arg;
    while (*p) {
        size_t bsCount = 0;
        while (*p == '\\') { bsCount++; p++; }
        if (*p == '\0') {
            for (size_t i = 0; i < bsCount * 2; i++) SPM_PUSH('\\');
            break;
        } else if (*p == '"') {
            for (size_t i = 0; i < bsCount * 2 + 1; i++) SPM_PUSH('\\');
            SPM_PUSH('"');
            p++;
        } else {
            for (size_t i = 0; i < bsCount; i++) SPM_PUSH('\\');
            SPM_PUSH(*p);
            p++;
        }
    }
    SPM_PUSH('"');
    (*buf)[*len] = '\0';
    #undef SPM_PUSH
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
#endif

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

static bool isSafeGitBranch(const char *str) {
    if (!str || str[0] == '\0' || str[0] == '-') return false;
    size_t len = strlen(str);
    if (len > 120) return false;
    if (strstr(str, "..") != NULL) return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)str[i];
        if (!isalnum(ch) && ch != '_' && ch != '.' && ch != '/' && ch != '-') return false;
    }
    return true;
}

static bool isGitSpec(const char *spec) {
    return strncmp(spec, "http://", 7) == 0 ||
           strncmp(spec, "https://", 8) == 0 ||
           strncmp(spec, "git@", 4) == 0 ||
           strncmp(spec, "git+", 4) == 0;
}

static bool isSafeGitUrl(const char *url) {
    if (!url || url[0] == '\0' || url[0] == '-') return false;
    if (!isGitSpec(url) && strncmp(url, "ssh://", 6) != 0) return false;
    size_t len = strlen(url);
    if (len >= 512) return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)url[i];
        if (ch <= 0x20 || ch == 0x7f) return false;
    }
    return true;
}

static void ensureDir(const char *path) {
#ifdef _WIN32
    _mkdir(path);
#else
    mkdir(path, 0755);
#endif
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

static void trimNewline(char *str) {
    size_t len = strlen(str);
    while (len > 0 && (str[len - 1] == '\n' || str[len - 1] == '\r')) {
        str[--len] = '\0';
    }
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
    SemVer actual = parseSemVer(actualStr);
    if (strncmp(constraint, ">=", 2) == 0) return compareSemVer(actual, parseSemVer(constraint + 2)) >= 0;
    if (strncmp(constraint, "<=", 2) == 0) return compareSemVer(actual, parseSemVer(constraint + 2)) <= 0;
    if (strncmp(constraint, "==", 2) == 0) return compareSemVer(actual, parseSemVer(constraint + 2)) == 0;
    if (constraint[0] == '>') return compareSemVer(actual, parseSemVer(constraint + 1)) > 0;
    if (constraint[0] == '<') return compareSemVer(actual, parseSemVer(constraint + 1)) < 0;
    return compareSemVer(actual, parseSemVer(constraint)) == 0;
}

static int cmdInit(void) {
    char projectName[128];
    char description[256];

    printf("project name: ");
    if (!fgets(projectName, sizeof(projectName), stdin)) return 1;
    trimNewline(projectName);
    if (!isIdentifierChars(projectName)) {
        fprintf(stderr, "fatal: invalid project name '%s'\n", projectName);
        return 1;
    }

    printf("description: ");
    if (!fgets(description, sizeof(description), stdin)) return 1;
    trimNewline(description);

    ensureDir("src");
    ensureDir("src/SPPCache");
    ensureDir("src/SPPOutput");

    FILE *toml = fopen("spm.config.toml", "w");
    if (!toml) {
        fprintf(stderr, "fatal: failed creating spm.config.toml\n");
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
        "[local]\n",
        projectName, description);
    fclose(toml);

    FILE *mainSpp = fopen("src/main.spp", "w");
    if (!mainSpp) return 1;
    fprintf(mainSpp,
        "// Welcome to S++!\n\n"
        "declare function Main() {\n"
        "    printf(\"Hello, World!\");\n"
        "    exit;\n"
        "}\n");
    fclose(mainSpp);

    FILE *gitignore = fopen(".gitignore", "w");
    if (gitignore) {
        fprintf(gitignore, "*.tmp\nSPPOutput/\nSPPCache/\n");
        fclose(gitignore);
    }

    printf("info: initialized project '%s'\n", projectName);
    return 0;
}

typedef struct {
    char name[128];
    char version[64];
    char libs[32][64];
    int libCount;
    char scriptKeys[32][64];
    char scriptPaths[32][256];
    int scriptCount;
    char depKeys[32][64];
    char depSpecs[32][256];
    int depCount;
    char localKeys[32][64];
    char localPaths[32][256];
    int localCount;
} SpmConfig;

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
    strcpy(cfg->libs[0], "m");
    cfg->libCount = 1;

    FILE *f = fopen("spm.config.toml", "r");
    if (!f) {
        if (required) {
            fprintf(stderr, "fatal: spm.config.toml not found in current directory\n");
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
                    if (cfg->libCount < 32 && len < 64) {
                        memcpy(cfg->libs[cfg->libCount], cursor + 1, (size_t)len);
                        cfg->libs[cfg->libCount][len] = '\0';
                        cfg->libCount++;
                    }
                    cursor = endQ + 1;
                }
            }
        } else if (strcmp(section, "scripts") == 0 && cfg->scriptCount < 32) {
            strncpy(cfg->scriptKeys[cfg->scriptCount], key, 63);
            stripQuotes(val, cfg->scriptPaths[cfg->scriptCount], 256);
            cfg->scriptCount++;
        } else if (strcmp(section, "dependencies") == 0 && cfg->depCount < 32) {
            strncpy(cfg->depKeys[cfg->depCount], key, 63);
            stripQuotes(val, cfg->depSpecs[cfg->depCount], 256);
            cfg->depCount++;
        } else if (strcmp(section, "local") == 0 && cfg->localCount < 32) {
            strncpy(cfg->localKeys[cfg->localCount], key, 63);
            stripQuotes(val, cfg->localPaths[cfg->localCount], 256);
            cfg->localCount++;
        }
    }

    fclose(f);
    return true;
}

static bool readPackageVersion(const char *seConfigPath, char *verOut) {
    FILE *f = fopen(seConfigPath, "r");
    if (!f) return false;
    strcpy(verOut, "0.0.0");
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "version", 7) == 0) {
            stripQuotes(line, verOut, 64);
            break;
        }
    }
    fclose(f);
    return true;
}

static int cloneGitPackage(const char *pkgName, const char *rawSpec) {
    if (!isIdentifierChars(pkgName)) {
        fprintf(stderr, "fatal: invalid package name '%s'\n", pkgName);
        return 1;
    }
    const char *urlStart = strncmp(rawSpec, "git+", 4) == 0 ? rawSpec + 4 : rawSpec;
    char url[512];
    char branch[128] = "";

    strncpy(url, urlStart, sizeof(url) - 1);
    url[sizeof(url) - 1] = '\0';

    char *hash = strchr(url, '#');
    char *atTag = strrchr(url, '@');
    char *gitMarker = strstr(url, ".git@");
    if (hash) {
        *hash = '\0';
        strncpy(branch, hash + 1, sizeof(branch) - 1);
    } else if (gitMarker) {
        *(gitMarker + 4) = '\0';
        strncpy(branch, gitMarker + 5, sizeof(branch) - 1);
    } else if (atTag && atTag > url + 4 && strncmp(url, "git@", 4) != 0) {
        *atTag = '\0';
        strncpy(branch, atTag + 1, sizeof(branch) - 1);
    }

    if (!isSafeGitUrl(url)) {
        fprintf(stderr, "fatal: invalid git repository url '%s'\n", url);
        return 1;
    }
    if (branch[0] && !isSafeGitBranch(branch)) {
        fprintf(stderr, "fatal: invalid git branch '%s'\n", branch);
        return 1;
    }

    char destDir[256];
    snprintf(destDir, sizeof(destDir), "spp_modules/%s", pkgName);
    removeDirRecursive(destDir);

    printf("info: fetching '%s' from %s%s%s\n", pkgName, url, branch[0] ? " @ " : "", branch);
    if (branch[0]) {
        char *args[] = { "git", "clone", "--depth", "1", "--branch", branch, "--", url, destDir, NULL };
        return runSubprocess(args, false);
    }
    char *args[] = { "git", "clone", "--depth", "1", "--", url, destDir, NULL };
    return runSubprocess(args, false);
}

static void extractRepoName(const char *url, char *outName, size_t maxLen) {
    const char *slash = strrchr(url, '/');
    const char *base = slash ? slash + 1 : url;
    strncpy(outName, base, maxLen - 1);
    outName[maxLen - 1] = '\0';
    char *dotGit = strstr(outName, ".git");
    if (dotGit) *dotGit = '\0';
}

static int cmdInstallUrl(SpmConfig *cfg, const char *url, const char *explicitName) {
    ensureDir("spp_modules");
    char pkgName[128];
    if (explicitName && explicitName[0]) {
        strncpy(pkgName, explicitName, sizeof(pkgName) - 1);
        pkgName[sizeof(pkgName) - 1] = '\0';
    } else {
        extractRepoName(url, pkgName, sizeof(pkgName));
    }

    if (!isIdentifierChars(pkgName)) {
        fprintf(stderr, "fatal: invalid package name '%s'\n", pkgName);
        return 1;
    }

    if (cloneGitPackage(pkgName, url) != 0) {
        fprintf(stderr, "fatal: failed cloning dependency '%s'\n", pkgName);
        return 1;
    }

    char sePath[512];
    snprintf(sePath, sizeof(sePath), "spp_modules/%s/se.config.toml", pkgName);
    char ver[64];
    if (!readPackageVersion(sePath, ver)) {
        fprintf(stderr, "warning: cloned repository lacks se.config.toml at %s\n", sePath);
    } else {
        printf("info: installed '%s' (%s)\n", pkgName, ver);
    }

    bool alreadyListed = false;
    for (int i = 0; i < cfg->depCount; i++) {
        if (strcmp(cfg->depKeys[i], pkgName) == 0) {
            alreadyListed = true;
            break;
        }
    }
    if (!alreadyListed && cfg->depCount < 32) {
        FILE *toml = fopen("spm.config.toml", "a");
        if (toml) {
            fprintf(toml, "\n# added by spm install\n[dependencies]\n%s = \"%s\"\n", pkgName, url);
            fclose(toml);
        }
        strncpy(cfg->depKeys[cfg->depCount], pkgName, 63);
        strncpy(cfg->depSpecs[cfg->depCount], url, 255);
        cfg->depCount++;
    }
    return 0;
}

static int cmdInstall(SpmConfig *cfg, int argc, char **argv) {
    if (argc >= 3 && isGitSpec(argv[2])) {
        const char *explicitName = (argc >= 5 && strcmp(argv[3], "--name") == 0) ? argv[4] : NULL;
        if (cmdInstallUrl(cfg, argv[2], explicitName) != 0) return 1;
    }

    ensureDir("spp_modules");
    FILE *lock = fopen("spm.lock", "w");
    if (!lock) return 1;
    fprintf(lock, "# auto-generated by spm v1.0.0\n\n");

    for (int i = 0; i < cfg->depCount; i++) {
        const char *dep = cfg->depKeys[i];
        const char *spec = cfg->depSpecs[i];
        if (!isIdentifierChars(dep)) {
            fclose(lock);
            fprintf(stderr, "fatal: invalid dependency name '%s'\n", dep);
            return 1;
        }
        char modPath[512];
        snprintf(modPath, sizeof(modPath), "spp_modules/%s/se.config.toml", dep);

        if (isGitSpec(spec)) {
            char dummyVer[64] = {0};
            if (!readPackageVersion(modPath, dummyVer)) {
                if (cloneGitPackage(dep, spec) != 0) {
                    fclose(lock);
                    fprintf(stderr, "fatal: failed cloning dependency '%s'\n", dep);
                    return 1;
                }
            }
            char ver[64] = "0.0.0";
            readPackageVersion(modPath, ver);
            fprintf(lock, "[package.%s]\nversion = \"%s\"\nsource = \"%s\"\n\n", dep, ver, spec);
        } else {
            char libLocal[512], libUsrLocal[512], libEnv[512];
            snprintf(libLocal, sizeof(libLocal), "lib/%s/se.config.toml", dep);
            snprintf(libUsrLocal, sizeof(libUsrLocal), "/usr/local/lib/spp/lib/%s/se.config.toml", dep);
            const char *sppHome = getenv("SPP_HOME");
            libEnv[0] = '\0';
            if (sppHome && sppHome[0]) {
                snprintf(libEnv, sizeof(libEnv), "%s/lib/%s/se.config.toml", sppHome, dep);
            }

            const char *resolved = NULL;
            char ver[64] = "0.0.0";

            if (readPackageVersion(modPath, ver)) resolved = modPath;
            else if (readPackageVersion(libLocal, ver)) resolved = libLocal;
            else if (libEnv[0] && readPackageVersion(libEnv, ver)) resolved = libEnv;
            else if (readPackageVersion(libUsrLocal, ver)) resolved = libUsrLocal;

            if (!resolved) {
                fclose(lock);
                fprintf(stderr, "fatal: package '%s' not found in spp_modules or global lib paths\n", dep);
                return 1;
            }
            if (!matchesConstraint(ver, spec)) {
                fclose(lock);
                fprintf(stderr, "fatal: version mismatch for '%s': installed %s, required %s\n", dep, ver, spec);
                return 1;
            }
            fprintf(lock, "[package.%s]\nversion = \"%s\"\nsource = \"%s\"\n\n", dep, ver, resolved);
            printf("info: resolved '%s' (%s)\n", dep, ver);
        }
    }

    fclose(lock);
    printf("info: wrote spm.lock\n");
    return 0;
}

static int cmdUpdate(SpmConfig *cfg) {
    for (int i = 0; i < cfg->depCount; i++) {
        if (!isIdentifierChars(cfg->depKeys[i])) {
            fprintf(stderr, "fatal: invalid dependency name '%s'\n", cfg->depKeys[i]);
            return 1;
        }
        if (isGitSpec(cfg->depSpecs[i])) {
            char modDir[256];
            snprintf(modDir, sizeof(modDir), "spp_modules/%s", cfg->depKeys[i]);
            printf("info: updating '%s'\n", cfg->depKeys[i]);
            char *args[] = { "git", "-C", modDir, "pull", "--ff-only", NULL };
            runSubprocess(args, false);
        }
    }
    return cmdInstall(cfg, 2, NULL);
}

static int cmdPack(void) {
    FILE *se = fopen("se.config.toml", "r");
    if (!se) {
        fprintf(stderr, "fatal: se.config.toml required in current directory to pack\n");
        return 1;
    }
    char name[128] = "package", version[64] = "0.1.0", header[128] = "", source[128] = "";
    char line[256];
    while (fgets(line, sizeof(line), se)) {
        if (strncmp(line, "name", 4) == 0) stripQuotes(line, name, sizeof(name));
        else if (strncmp(line, "version", 7) == 0) stripQuotes(line, version, sizeof(version));
        else if (strncmp(line, "header", 6) == 0) stripQuotes(line, header, sizeof(header));
        else if (strncmp(line, "sources", 7) == 0) stripQuotes(line, source, sizeof(source));
    }
    fclose(se);

    if (!isIdentifierChars(name) || !isSafeVersionStr(version) ||
        !isSafeRelativeFile(header) || !isSafeRelativeFile(source)) {
        fprintf(stderr, "fatal: unsafe package metadata in se.config.toml\n");
        return 1;
    }

    char archiveName[256];
    snprintf(archiveName, sizeof(archiveName), "%s-%s.tar.gz", name, version);
    char *tarArgs[] = { "tar", "-czf", archiveName, "se.config.toml", header, source, NULL };
    if (runSubprocess(tarArgs, false) != 0) {
        fprintf(stderr, "fatal: failed creating archive %s\n", archiveName);
        return 1;
    }
    printf("info: packed '%s'\n", archiveName);
    return 0;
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
    printf("info: cleaned src/SPPCache and src/SPPOutput\n");
    return 0;
}

static void printCommandArgs(char *const argv[]) {
    printf("info:");
    for (int i = 0; argv[i]; i++) printf(" %s", argv[i]);
    printf("\n");
}

static int buildTarget(SpmConfig *cfg, const char *targetPath, const char *outputName, int extraArgc, char **extraArgv, bool quiet, bool useSanitize) {
    if (!isIdentifierChars(outputName)) {
        fprintf(stderr, "fatal: invalid build output name '%s'\n", outputName);
        return 1;
    }
    ensureDir("src");
    ensureDir("src/SPPCache");
    ensureDir("src/SPPOutput");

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

    for (int i = 0; i < cfg->localCount; i++) {
        if (!isIdentifierChars(cfg->localKeys[i])) continue;
        char pkgArg[512];
        snprintf(pkgArg, sizeof(pkgArg), "%s=%s", cfg->localKeys[i], cfg->localPaths[i]);
        argListPush(&sppcArgs, "--pkg");
        argListPush(&sppcArgs, pkgArg);
    }
    for (int i = 0; i < cfg->depCount; i++) {
        if (!isIdentifierChars(cfg->depKeys[i])) continue;
        char modPath[256];
        snprintf(modPath, sizeof(modPath), "spp_modules/%s/se.config.toml", cfg->depKeys[i]);
        FILE *probe = fopen(modPath, "r");
        if (probe) {
            fclose(probe);
            char pkgArg[512];
            snprintf(pkgArg, sizeof(pkgArg), "%s=%s", cfg->depKeys[i], modPath);
            argListPush(&sppcArgs, "--pkg");
            argListPush(&sppcArgs, pkgArg);
        }
    }
    for (int i = 0; i < extraArgc; i++) {
        argListPush(&sppcArgs, extraArgv[i]);
    }

    if (!quiet) printCommandArgs(sppcArgs.items);
    int rc = runSubprocess(sppcArgs.items, quiet);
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
    for (int i = 0; i < cfg->libCount; i++) {
        if (!isIdentifierChars(cfg->libs[i])) {
            argListFree(&gccArgs);
            fprintf(stderr, "fatal: invalid library name '%s'\n", cfg->libs[i]);
            return 1;
        }
        char libFlag[128];
        snprintf(libFlag, sizeof(libFlag), "-l%s", cfg->libs[i]);
        argListPush(&gccArgs, libFlag);
    }

    if (!quiet) printCommandArgs(gccArgs.items);
    rc = runSubprocess(gccArgs.items, quiet);
    argListFree(&gccArgs);
    if (rc != 0) return 1;

    if (!quiet) printf("info: built '%s'\n", binArtifact);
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
        fprintf(stderr, "fatal: test target '%s' does not exist\n", testTarget);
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
        printf("warning: no .spp test files found in '%s'\n", testTarget);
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
                printf("info: %s - PASS (expected error, %lldms)\n", testFiles[i], elapsed);
                passed++;
            } else {
                printf("error: %s - FAIL (expected compile error, but succeeded, %lldms)\n", testFiles[i], elapsed);
                failed++;
            }
        } else {
            char outName[64];
            snprintf(outName, sizeof(outName), "testRunner_%d", i);
            if (buildTarget(cfg, testFiles[i], outName, extraArgc, extraArgv, true, useSanitize) != 0) {
                printf("error: %s - BUILD FAIL\n", testFiles[i]);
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
                    printf("info: %s - PASS (%lldms)\n", testFiles[i], elapsed);
                    passed++;
                } else {
                    printf("error: %s - FAIL (exit %d, %lldms)\n", testFiles[i], rc, elapsed);
                    failed++;
                }
            }
        }
        free(testFiles[i]);
    }
    free(testFiles);

    printf("info: test summary: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: spm <init|install|update|pack|build|run|test|clean|--version> [args]\n");
        return 1;
    }

    if (strcmp(argv[1], "--version") == 0 || strcmp(argv[1], "-v") == 0) {
        printf("spm v1.0.0\n");
        return 0;
    }

    if (strcmp(argv[1], "init") == 0) return cmdInit();
    if (strcmp(argv[1], "pack") == 0) return cmdPack();
    if (strcmp(argv[1], "clean") == 0) return cmdClean();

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
            if (strcmp(cfg.scriptKeys[i], "entry") == 0) {
                entryPath = cfg.scriptPaths[i];
                break;
            }
        }
        return buildTarget(&cfg, entryPath, cfg.name, argc - 2, argv + 2, false, false);
    }

    if (strcmp(argv[1], "run") == 0) {
        const char *scriptKey = argc >= 3 ? argv[2] : "entry";
        if (!isIdentifierChars(scriptKey)) {
            fprintf(stderr, "fatal: invalid script name '%s'\n", scriptKey);
            return 1;
        }
        const char *scriptPath = NULL;
        for (int i = 0; i < cfg.scriptCount; i++) {
            if (strcmp(cfg.scriptKeys[i], scriptKey) == 0) {
                scriptPath = cfg.scriptPaths[i];
                break;
            }
        }
        if (!scriptPath) {
            fprintf(stderr, "fatal: script '%s' not defined in [scripts]\n", scriptKey);
            return 1;
        }
        if (buildTarget(&cfg, scriptPath, scriptKey, argc > 3 ? argc - 3 : 0, argc > 3 ? argv + 3 : NULL, false, false) != 0) {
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

    fprintf(stderr, "fatal: unknown command '%s'\n", argv[1]);
    return 1;
}