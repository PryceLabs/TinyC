/* Read trusted, administrator-owned site trees before starting any workers. */
#ifdef _WIN32
#include <windows.h>
#define ci_cmp _stricmp
#else
#include <dirent.h>
#include <fcntl.h>
#include <strings.h>
#include <sys/stat.h>
#define ci_cmp strcasecmp
#endif

#define MAX_FILES 2048
#define MAX_SITES 16
#define MAX_FILE (8u * 1024 * 1024)
#define MAX_CACHE (32u * 1024 * 1024)
#define PATH_CAP 1024
typedef struct {
    const char *name, *root;
} Site;
typedef struct {
    int site;
    int size;
    char *url;
    const char *type;
    char *data;
    unsigned long long fingerprint;
} Asset;
static Site sites[MAX_SITES];
static int site_count;
static Asset assets[MAX_FILES];
static size_t count_assets, cached;
static int status_enabled, precompressed;

static const char *mime(const char *name) {
    static const struct {
        const char *ext, *type;
    } types[] = {{".html", "text/html; charset=utf-8"},
                 {".css", "text/css; charset=utf-8"},
                 {".js", "text/javascript"},
                 {".mjs", "text/javascript"},
                 {".json", "application/json"},
                 {".txt", "text/plain; charset=utf-8"},
                 {".xml", "application/xml"},
                 {".png", "image/png"},
                 {".jpg", "image/jpeg"},
                 {".jpeg", "image/jpeg"},
                 {".gif", "image/gif"},
                 {".webp", "image/webp"},
                 {".ico", "image/x-icon"},
                 {".svg", "image/svg+xml"},
                 {".avif", "image/avif"},
                 {".woff", "font/woff"},
                 {".woff2", "font/woff2"},
                 {".pdf", "application/pdf"},
                 {".wasm", "application/wasm"},
                 {".webmanifest", "application/manifest+json"}};
    const char *dot = strrchr(name, '.');
    if (precompressed && dot && (!strcmp(dot, ".br") || !strcmp(dot, ".gz")))
        return "sidecar";
    if (dot)
        for (size_t i = 0; i < sizeof types / sizeof *types; i++)
            if (!ci_cmp(dot, types[i].ext))
                return types[i].type;
    return NULL;
}

static int safe_name(const char *name) {
    return name[0] != '.' && *name &&
           !name[strspn(name,
                        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.~")];
}

static int compare_assets(const void *left, const void *right) {
    const Asset *a = left, *b = right;
    return a->site == b->site ? strcmp(a->url, b->url) : a->site - b->site;
}

static const Asset *lookup(int site, char *url) {
    Asset key = {.site = site, .url = url};
    return bsearch(&key, assets, count_assets, sizeof *assets, compare_assets);
}

static int cache_file(int site, const char *url, const char *type, FILE *file, long long n) {
    if (n < 0 || n > MAX_FILE || count_assets >= MAX_FILES || cached + (size_t)n > MAX_CACHE) {
        fprintf(stderr, "Site cache limit exceeded at %s\n", url);
        return 0;
    }
    char *data = malloc((size_t)n + 1), *key = malloc(strlen(url) + 1);
    if (!data || !key || fread(data, 1, (size_t)n + 1, file) != (size_t)n || ferror(file)) {
        free(data);
        free(key);
        return 0;
    }
    strcpy(key, url);
    /* A weak cache validator, computed once on startup. */
    unsigned long long hash = 14695981039346656037ULL;
    for (long long i = 0; i < n; i++)
        hash = (hash ^ (unsigned char)data[i]) * 1099511628211ULL;
    assets[count_assets++] = (Asset){site, (int)n, key, type, data, hash};
    cached += (size_t)n;
    return 1;
}

#ifdef _WIN32
static int scan_dir(int site, const char *prefix, const char *dir, int depth) {
    char pattern[PATH_CAP];
    if (depth > 16 || snprintf(pattern, sizeof pattern, "%s\\*", dir) >= (int)sizeof pattern)
        return 0;
    DWORD attrs = GetFileAttributesA(dir);
    if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY) ||
        (attrs & FILE_ATTRIBUTE_REPARSE_POINT))
        return 0;
    WIN32_FIND_DATAA item;
    HANDLE search = FindFirstFileA(pattern, &item);
    if (search == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_FILE_NOT_FOUND;
    int ok = 1;
    do {
        const char *name = item.cFileName;
        if (!safe_name(name) ||
            (item.dwFileAttributes &
             (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)))
            continue;
        char path[PATH_CAP], url[PATH_CAP];
        if (snprintf(path, sizeof path, "%s\\%s", dir, name) >= (int)sizeof path ||
            snprintf(url, sizeof url, "%s/%s", prefix, name) >= (int)sizeof url) {
            ok = 0;
            break;
        }
        if (item.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            ok = scan_dir(site, url, path, depth + 1);
        else if (mime(name)) {
            HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                                   FILE_FLAG_OPEN_REPARSE_POINT, NULL);
            if (h == INVALID_HANDLE_VALUE) {
                ok = 0;
                break;
            }
            BY_HANDLE_FILE_INFORMATION info;
            if (!GetFileInformationByHandle(h, &info) || info.nNumberOfLinks != 1 ||
                (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                CloseHandle(h);
                continue;
            }
            int fd = _open_osfhandle((intptr_t)h, _O_RDONLY | _O_BINARY);
            if (fd < 0) {
                CloseHandle(h);
                ok = 0;
                break;
            }
            FILE *f = _fdopen(fd, "rb");
            if (!f) {
                _close(fd);
                ok = 0;
                break;
            }
            ok = cache_file(site, url, mime(name), f,
                            info.nFileSizeHigh ? -1LL : (long long)info.nFileSizeLow);
            fclose(f);
        }
        if (!ok)
            break;
    } while (FindNextFileA(search, &item));
    if (GetLastError() != ERROR_NO_MORE_FILES)
        ok = 0;
    FindClose(search);
    return ok;
}
#else
static int scan_dir(int site, const char *prefix, int fd, int depth) {
    if (fd < 0)
        return 0;
    DIR *dir = fdopendir(fd);
    if (!dir) {
        close(fd);
        return 0;
    }
    int ok = depth <= 16;
    while (ok) {
        errno = 0;
        struct dirent *entry = readdir(dir);
        if (!entry) {
            if (errno)
                ok = 0;
            break;
        }
        const char *name = entry->d_name;
        if (!safe_name(name))
            continue;
        struct stat st;
        if (fstatat(fd, name, &st, AT_SYMLINK_NOFOLLOW) < 0) {
            ok = 0;
            break;
        }
        char url[PATH_CAP];
        if (snprintf(url, sizeof url, "%s/%s", prefix, name) >= (int)sizeof url) {
            ok = 0;
            break;
        }
        if (S_ISDIR(st.st_mode)) {
            ok = scan_dir(site, url, openat(fd, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW),
                          depth + 1);
        } else if (S_ISREG(st.st_mode) && st.st_nlink == 1 && mime(name)) {
            int child = openat(fd, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
            if (child < 0) {
                ok = 0;
                break;
            }
            if (fstat(child, &st) < 0 || !S_ISREG(st.st_mode) || st.st_nlink != 1) {
                close(child);
                ok = 0;
                break;
            }
            FILE *f = fdopen(child, "rb");
            if (!f) {
                close(child);
                ok = 0;
                break;
            }
            ok = cache_file(site, url, mime(name), f, st.st_size);
            fclose(f);
        }
    }
    closedir(dir);
    return ok;
}
#endif

static int load_assets(void) {
    for (int i = 0; i < site_count; i++) {
        size_t before = count_assets;
#ifdef _WIN32
        int ok = scan_dir(i, "", sites[i].root, 0);
#else
        int ok = scan_dir(i, "", open(sites[i].root, O_RDONLY | O_DIRECTORY | O_NOFOLLOW), 0);
#endif
        if (!ok || count_assets == before) {
            fprintf(stderr, "Cannot load site or no supported files in %s\n", sites[i].root);
            return 0;
        }
    }
    qsort(assets, count_assets, sizeof *assets, compare_assets);
    printf("Loaded %zu files (%zu bytes) across %d site(s)\n", count_assets, cached, site_count);
    return 1;
}
