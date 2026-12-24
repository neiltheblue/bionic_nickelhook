#include <NickelHook.h>
#include <QFile>
#include <QIODeviceBase>
#include <QString>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <ctime>
#include <unordered_set>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>


// libzip read-only types
struct zip;
struct zip_file;
struct zip_stat {
    uint64_t valid;
    const char *name;
    uint64_t index;
    uint64_t size;
    uint64_t comp_size;
    time_t mtime;
    uint32_t crc;
    uint16_t comp_method;
    uint16_t encryption_method;
    uint32_t flags;
};

#define ZIP_RDONLY 16

static struct zip *(*fn_zip_open)(const char *path, int flags, int *errorp) = nullptr;
static int (*fn_zip_get_num_files)(struct zip *za) = nullptr;
static void (*fn_zip_stat_init)(struct zip_stat *sb) = nullptr;
static int (*fn_zip_stat_index)(struct zip *za, uint64_t index, int flags, struct zip_stat *sb) = nullptr;
static struct zip_file *(*fn_zip_fopen_index)(struct zip *za, uint64_t index, int flags) = nullptr;
static int64_t (*fn_zip_fread)(struct zip_file *zf, void *buf, uint64_t nbytes) = nullptr;
static int (*fn_zip_fclose)(struct zip_file *zf) = nullptr;
static int (*fn_zip_close)(struct zip *za) = nullptr;

// zlib symbols (resolved from RTLD_DEFAULT)
struct z_stream_s {
    const uint8_t *next_in;
    unsigned int avail_in;
    unsigned long total_in;
    uint8_t *next_out;
    unsigned int avail_out;
    unsigned long total_out;
    const char *msg;
    void *state;
    void *zalloc;
    void *zfree;
    void *opaque;
    int data_type;
    unsigned long adler;
    unsigned long reserved;
};

static const char *(*fn_zlibVersion)() = nullptr;
static unsigned long (*fn_crc32)(unsigned long crc, const uint8_t *buf, unsigned int len) = nullptr;
static int (*fn_deflateInit2_)(struct z_stream_s *strm, int level, int method, int windowBits, int memLevel, int strategy, const char *version, int stream_size) = nullptr;
static int (*fn_deflate)(struct z_stream_s *strm, int flush) = nullptr;
static int (*fn_deflateEnd)(struct z_stream_s *strm) = nullptr;

// Hooked file-open functions
static FILE *(*orig_rmsdk_fopen)(const char *pathname, const char *mode) = nullptr;
static int (*orig_rmsdk_open)(const char *pathname, int flags, ...) = nullptr;
static FILE *(*orig_nickel_fopen)(const char *pathname, const char *mode) = nullptr;
static int (*orig_nickel_open64)(const char *pathname, int flags, ...) = nullptr;
static int (*orig_nickel_open)(const char *pathname, int flags, ...) = nullptr;
static int (*orig_nickel_openat64)(int dirfd, const char *pathname, int flags, ...) = nullptr;
static bool (*orig_qfile_open)(QFile *self, QIODeviceBase::OpenMode mode) = nullptr;

static std::mutex cacheMutex;

static std::string getBackupPathFor(const char *origPath) {
    mkdir("/mnt/onboard/.adds/bionickobo", 0755);
    mkdir("/mnt/onboard/.adds/bionickobo/backups", 0755);
    uint64_t h = 14695981039346656037ULL;
    for (const char *p = origPath; *p; p++) {
        h ^= static_cast<unsigned char>(*p);
        h *= 1099511628211ULL;
    }
    char buf[192];
    std::snprintf(buf, sizeof(buf), "/mnt/onboard/.adds/bionickobo/backups/%016llx.orig.epub", static_cast<unsigned long long>(h));
    return std::string(buf);
}

static bool endsWithIgnoreCase(const char *str, const char *suffix) {
    if (!str || !suffix) return false;
    size_t slen = std::strlen(str);
    size_t xlen = std::strlen(suffix);
    if (slen < xlen) return false;
    const char *p = str + (slen - xlen);
    for (size_t i = 0; i < xlen; i++) {
        if (std::tolower(static_cast<unsigned char>(p[i])) !=
            std::tolower(static_cast<unsigned char>(suffix[i]))) {
            return false;
        }
    }
    return true;
}

static std::unordered_set<std::string> verifiedBooks;

static bool isBionicDisabled() {
    static time_t lastCheck = 0;
    static bool cachedDisabled = false;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    if (ts.tv_sec - lastCheck >= 3) {
        lastCheck = ts.tv_sec;
        struct stat st;
        cachedDisabled = (stat("/mnt/onboard/.adds/bionickobo/disabled", &st) == 0);
    }
    return cachedDisabled;
}

static bool isTargetEpub(const char *path) {
    if (!path) return false;
    // Fast suffix check first: immediately ignore 99.9% of non-EPUB file opens
    if (!endsWithIgnoreCase(path, ".epub")) return false;
    if (std::strncmp(path, "/mnt/onboard/", 13) != 0) return false;
    if (std::strncmp(path, "/mnt/onboard/.adds/", 19) == 0) return false;
    if (std::strstr(path, "BIONIC_TEST") != nullptr) return false;
    if (isBionicDisabled()) return false;
    return true;
}

static bool isHtmlEntry(const char *name) {
    return endsWithIgnoreCase(name, ".xhtml") ||
           endsWithIgnoreCase(name, ".html")  ||
           endsWithIgnoreCase(name, ".htm");
}

static size_t bionicPrefixLen(size_t charCount) {
    if (charCount <= 1) return 1;
    if (charCount <= 3) return 1;
    if (charCount <= 5) return 2;
    return static_cast<size_t>(std::ceil(charCount * 0.45));
}

static bool isAsciiAlpha(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static std::string transformXhtmlToBionic(const char *data, size_t len, size_t &wordsBolded) {
    std::string out;
    out.reserve(len + len / 3);
    wordsBolded = 0;

    bool inBody = false;
    bool skipBlock = false;
    size_t i = 0;

    while (i < len) {
        if (data[i] == '<') {
            size_t tagStart = i;
            size_t j = i + 1;
            if (j + 2 < len && data[j] == '!' && data[j + 1] == '-' && data[j + 2] == '-') {
                j += 3;
                while (j + 2 < len && !(data[j] == '-' && data[j + 1] == '-' && data[j + 2] == '>')) {
                    j++;
                }
                if (j + 2 < len) j += 3;
                out.append(data + tagStart, j - tagStart);
                i = j;
                continue;
            }

            while (j < len && data[j] != '>') {
                j++;
            }
            if (j < len) j++;

            size_t nameStart = tagStart + 1;
            bool isClosing = false;
            bool isSelfClosing = (j >= tagStart + 3 && data[j - 2] == '/');
            if (nameStart < j && data[nameStart] == '/') {
                isClosing = true;
                nameStart++;
            }
            size_t nameEnd = nameStart;
            while (nameEnd < j && (std::isalnum(static_cast<unsigned char>(data[nameEnd])) ||
                                   data[nameEnd] == ':' || data[nameEnd] == '-')) {
                nameEnd++;
            }
            std::string tagName;
            tagName.reserve(nameEnd - nameStart);
            for (size_t k = nameStart; k < nameEnd; k++) {
                tagName.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(data[k]))));
            }

            if (!isSelfClosing) {
                if (tagName == "body") {
                    inBody = !isClosing;
                } else if (tagName == "style" || tagName == "script" || tagName == "title" || tagName == "head") {
                    skipBlock = !isClosing;
                }
            }

            out.append(data + tagStart, j - tagStart);
            i = j;
        } else if (data[i] == '&') {
            size_t j = i + 1;
            while (j < len && data[j] != ';' && data[j] != '<' &&
                   !std::isspace(static_cast<unsigned char>(data[j])) && (j - i) < 16) {
                j++;
            }
            if (j < len && data[j] == ';') {
                j++;
            }
            out.append(data + i, j - i);
            i = j;
        } else if (inBody && !skipBlock && isAsciiAlpha(static_cast<unsigned char>(data[i]))) {
            size_t wordStart = i;
            while (i < len && isAsciiAlpha(static_cast<unsigned char>(data[i]))) {
                i++;
            }
            size_t wordLen = i - wordStart;
            size_t cut = bionicPrefixLen(wordLen);
            if (cut > wordLen) cut = wordLen;

            out.append("<span style=\"font-weight:bold\">");
            out.append(data + wordStart, cut);
            out.append("</span>", 7);
            if (cut < wordLen) {
                out.append(data + wordStart + cut, wordLen - cut);
            }
            wordsBolded++;
        } else {
            out.push_back(data[i]);
            i++;
        }
    }

    return out;
}

static bool rawDeflate(const uint8_t *src, size_t srcLen, std::vector<uint8_t> &dst) {
    if (!fn_deflateInit2_ || !fn_deflate || !fn_deflateEnd) return false;
    z_stream_s strm;
    std::memset(&strm, 0, sizeof(strm));
    const char *zver = fn_zlibVersion ? fn_zlibVersion() : "1.3.1";
    if (fn_deflateInit2_(&strm, 6, 8, -15, 8, 0, zver, sizeof(z_stream_s)) != 0) {
        return false;
    }
    dst.resize(srcLen + (srcLen / 10) + 64);
    strm.next_in = src;
    strm.avail_in = static_cast<unsigned int>(srcLen);
    strm.next_out = dst.data();
    strm.avail_out = static_cast<unsigned int>(dst.size());
    int ret = fn_deflate(&strm, 4);
    fn_deflateEnd(&strm);
    if (ret != 1) return false;
    dst.resize(strm.total_out);
    return true;
}

static void writeLe16(FILE *f, uint16_t v) {
    uint8_t b[2] = { static_cast<uint8_t>(v & 0xff), static_cast<uint8_t>((v >> 8) & 0xff) };
    fwrite(b, 1, 2, f);
}

static void writeLe32(FILE *f, uint32_t v) {
    uint8_t b[4] = {
        static_cast<uint8_t>(v & 0xff),
        static_cast<uint8_t>((v >> 8) & 0xff),
        static_cast<uint8_t>((v >> 16) & 0xff),
        static_cast<uint8_t>((v >> 24) & 0xff)
    };
    fwrite(b, 1, 4, f);
}

struct CentralDirRecord {
    std::string name;
    uint16_t method;
    uint32_t crc;
    uint32_t compSize;
    uint32_t uncompSize;
    uint32_t localHeaderOffset;
};

static bool copyFileRaw(const char *src, const char *dst) {
    FILE *in = orig_nickel_fopen ? orig_nickel_fopen(src, "rb") : fopen(src, "rb");
    if (!in) return false;
    FILE *out = orig_nickel_fopen ? orig_nickel_fopen(dst, "wb") : fopen(dst, "wb");
    if (!out) { fclose(in); return false; }
    char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) { fclose(in); fclose(out); return false; }
    }
    fclose(in);
    fclose(out);
    return true;
}

static void ensureBionicInPlace(const char *origPath) {
    if (!fn_zip_open || !fn_zip_get_num_files || !fn_zip_stat_init ||
        !fn_zip_stat_index || !fn_zip_fopen_index || !fn_zip_fread ||
        !fn_zip_fclose || !fn_zip_close || !fn_crc32) {
        return;
    }

    std::lock_guard<std::mutex> lock(cacheMutex);
    struct stat origSt;
    if (stat(origPath, &origSt) != 0) return;
    std::string cacheKey = std::string(origPath) + ":" + std::to_string(origSt.st_mtime) + ":" + std::to_string(origSt.st_size);
    if (verifiedBooks.find(cacheKey) != verifiedBooks.end()) {
        return;
    }

    int zipErr = 0;
    struct zip *za = fn_zip_open(origPath, ZIP_RDONLY, &zipErr);
    if (!za) return;

    int numFiles = fn_zip_get_num_files(za);
    // Check if already transformed (META-INF/bionickobo.done marker present)
    for (int i = 0; i < numFiles; i++) {
        struct zip_stat sb;
        fn_zip_stat_init(&sb);
        if (fn_zip_stat_index(za, static_cast<uint64_t>(i), 0, &sb) == 0 && sb.name &&
            std::strcmp(sb.name, "META-INF/bionickobo.done") == 0) {
            fn_zip_close(za);
            verifiedBooks.insert(cacheKey);
            return;
        }
    }

    // Save pristine backup + original path mapping once
    std::string backupPath = getBackupPathFor(origPath);
    struct stat bst;
    if (stat(backupPath.c_str(), &bst) != 0) {
        if (copyFileRaw(origPath, backupPath.c_str())) {
            std::string mapPath = backupPath + ".path";
            FILE *mf = orig_nickel_fopen ? orig_nickel_fopen(mapPath.c_str(), "wb") : fopen(mapPath.c_str(), "wb");
            if (mf) {
                fwrite(origPath, 1, std::strlen(origPath), mf);
                fclose(mf);
            }
        }
    }

    std::string tmpWritePath = "/tmp/bionic_stage.epub";
    FILE *out = orig_nickel_fopen ? orig_nickel_fopen(tmpWritePath.c_str(), "wb") : fopen(tmpWritePath.c_str(), "wb");
    if (!out) {
        fn_zip_close(za);
        return;
    }

    std::vector<CentralDirRecord> cdRecords;
    cdRecords.reserve(numFiles + 1);

    std::vector<int> order;
    order.reserve(numFiles);
    for (int i = 0; i < numFiles; i++) {
        struct zip_stat sb;
        fn_zip_stat_init(&sb);
        if (fn_zip_stat_index(za, static_cast<uint64_t>(i), 0, &sb) == 0 && sb.name &&
            std::strcmp(sb.name, "mimetype") == 0) {
            order.push_back(i);
        }
    }
    for (int i = 0; i < numFiles; i++) {
        struct zip_stat sb;
        fn_zip_stat_init(&sb);
        if (fn_zip_stat_index(za, static_cast<uint64_t>(i), 0, &sb) == 0 && sb.name &&
            std::strcmp(sb.name, "mimetype") != 0) {
            order.push_back(i);
        }
    }

    size_t totalChapters = 0;
    size_t totalWords = 0;

    auto writeZipEntry = [&](const char *entryName, const uint8_t *payloadPtr, size_t payloadLen, bool allowCompress) {
        uint32_t crc = static_cast<uint32_t>(fn_crc32(0L, nullptr, 0));
        if (payloadLen > 0) {
            crc = static_cast<uint32_t>(fn_crc32(crc, payloadPtr, static_cast<unsigned int>(payloadLen)));
        }
        uint16_t method = 0;
        std::vector<uint8_t> compressed;
        const uint8_t *writePtr = payloadPtr;
        uint32_t writeLen = static_cast<uint32_t>(payloadLen);

        if (allowCompress && payloadLen > 64 && rawDeflate(payloadPtr, payloadLen, compressed) && compressed.size() < payloadLen) {
            method = 8;
            writePtr = compressed.data();
            writeLen = static_cast<uint32_t>(compressed.size());
        }

        uint32_t localOffset = static_cast<uint32_t>(ftell(out));
        uint16_t nameLen = static_cast<uint16_t>(std::strlen(entryName));

        writeLe32(out, 0x04034b50);
        writeLe16(out, 20);
        writeLe16(out, 0);
        writeLe16(out, method);
        writeLe16(out, 0);
        writeLe16(out, 0x0021);
        writeLe32(out, crc);
        writeLe32(out, writeLen);
        writeLe32(out, static_cast<uint32_t>(payloadLen));
        writeLe16(out, nameLen);
        writeLe16(out, 0);
        fwrite(entryName, 1, nameLen, out);
        if (writeLen > 0) {
            fwrite(writePtr, 1, writeLen, out);
        }
        cdRecords.push_back({ std::string(entryName), method, crc, writeLen, static_cast<uint32_t>(payloadLen), localOffset });
    };

    for (int idx : order) {
        struct zip_stat sb;
        fn_zip_stat_init(&sb);
        if (fn_zip_stat_index(za, static_cast<uint64_t>(idx), 0, &sb) != 0 || !sb.name) continue;

        struct zip_file *zf = fn_zip_fopen_index(za, static_cast<uint64_t>(idx), 0);
        if (!zf) continue;

        std::vector<uint8_t> raw(static_cast<size_t>(sb.size));
        uint64_t totalRead = 0;
        while (totalRead < sb.size) {
            int64_t r = fn_zip_fread(zf, raw.data() + totalRead, sb.size - totalRead);
            if (r <= 0) break;
            totalRead += static_cast<uint64_t>(r);
        }
        fn_zip_fclose(zf);
        if (totalRead != sb.size) continue;

        const uint8_t *payloadPtr = raw.data();
        size_t payloadLen = raw.size();
        std::string transformed;

        if (isHtmlEntry(sb.name) && payloadLen > 0) {
            size_t words = 0;
            transformed = transformXhtmlToBionic(reinterpret_cast<const char *>(raw.data()), raw.size(), words);
            if (words > 0) {
                payloadPtr = reinterpret_cast<const uint8_t *>(transformed.data());
                payloadLen = transformed.size();
                totalChapters++;
                totalWords += words;
            }
        }

        writeZipEntry(sb.name, payloadPtr, payloadLen, false);
    }

    // Add idempotency marker so we never re-process this EPUB
    const char *marker = "1";
    writeZipEntry("META-INF/bionickobo.done", reinterpret_cast<const uint8_t *>(marker), 1, false);

    fn_zip_close(za);

    uint32_t cdStartOffset = static_cast<uint32_t>(ftell(out));
    for (const auto &rec : cdRecords) {
        uint16_t nameLen = static_cast<uint16_t>(rec.name.size());
        writeLe32(out, 0x02014b50);
        writeLe16(out, 20);
        writeLe16(out, 20);
        writeLe16(out, 0);
        writeLe16(out, rec.method);
        writeLe16(out, 0);
        writeLe16(out, 0x0021);
        writeLe32(out, rec.crc);
        writeLe32(out, rec.compSize);
        writeLe32(out, rec.uncompSize);
        writeLe16(out, nameLen);
        writeLe16(out, 0);
        writeLe16(out, 0);
        writeLe16(out, 0);
        writeLe16(out, 0);
        writeLe32(out, 0);
        writeLe32(out, rec.localHeaderOffset);
        fwrite(rec.name.data(), 1, nameLen, out);
    }

    uint32_t cdEndOffset = static_cast<uint32_t>(ftell(out));
    writeLe32(out, 0x06054b50);
    writeLe16(out, 0);
    writeLe16(out, 0);
    writeLe16(out, static_cast<uint16_t>(cdRecords.size()));
    writeLe16(out, static_cast<uint16_t>(cdRecords.size()));
    writeLe32(out, cdEndOffset - cdStartOffset);
    writeLe32(out, cdStartOffset);
    writeLe16(out, 0);

    fclose(out);
    if (copyFileRaw(tmpWritePath.c_str(), origPath)) {
        unlink(tmpWritePath.c_str());
    } else {
        unlink(tmpWritePath.c_str());
    }
}

extern "C" bool hook_qfile_open(QFile *self, QIODeviceBase::OpenMode mode) {
    if (self && (mode & QIODeviceBase::ReadOnly) && !(mode & QIODeviceBase::WriteOnly)) {
        QString fn = self->fileName();
        if (fn.endsWith(QStringLiteral(".epub"), Qt::CaseInsensitive) &&
            fn.startsWith(QStringLiteral("/mnt/onboard/"))) {
            QByteArray utf8 = fn.toUtf8();
            const char *path = utf8.constData();
            if (isTargetEpub(path)) {
                ensureBionicInPlace(path);
            }
        }
    }
    return orig_qfile_open ? orig_qfile_open(self, mode) : false;
}

extern "C" FILE *hook_rmsdk_fopen(const char *pathname, const char *mode) {
    if (mode && std::strchr(mode, 'r') && !std::strchr(mode, 'w') && !std::strchr(mode, '+') && isTargetEpub(pathname)) {
        ensureBionicInPlace(pathname);
    }
    return orig_rmsdk_fopen ? orig_rmsdk_fopen(pathname, mode) : nullptr;
}

extern "C" int hook_rmsdk_open(const char *pathname, int flags, ...) {
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = static_cast<mode_t>(va_arg(ap, int));
        va_end(ap);
    }
    if ((flags & O_ACCMODE) == O_RDONLY && isTargetEpub(pathname)) {
        ensureBionicInPlace(pathname);
    }
    if (!orig_rmsdk_open) return -1;
    return (flags & O_CREAT) ? orig_rmsdk_open(pathname, flags, mode) : orig_rmsdk_open(pathname, flags);
}

extern "C" FILE *hook_nickel_fopen(const char *pathname, const char *mode) {
    if (mode && std::strchr(mode, 'r') && !std::strchr(mode, 'w') && !std::strchr(mode, '+') && isTargetEpub(pathname)) {
        ensureBionicInPlace(pathname);
    }
    return orig_nickel_fopen ? orig_nickel_fopen(pathname, mode) : nullptr;
}

extern "C" int hook_nickel_open64(const char *pathname, int flags, ...) {
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = static_cast<mode_t>(va_arg(ap, int));
        va_end(ap);
    }
    if ((flags & O_ACCMODE) == O_RDONLY && isTargetEpub(pathname)) {
        ensureBionicInPlace(pathname);
    }
    if (!orig_nickel_open64) return -1;
    return (flags & O_CREAT) ? orig_nickel_open64(pathname, flags, mode) : orig_nickel_open64(pathname, flags);
}

extern "C" int hook_nickel_open(const char *pathname, int flags, ...) {
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = static_cast<mode_t>(va_arg(ap, int));
        va_end(ap);
    }
    if ((flags & O_ACCMODE) == O_RDONLY && isTargetEpub(pathname)) {
        ensureBionicInPlace(pathname);
    }
    if (!orig_nickel_open) return -1;
    return (flags & O_CREAT) ? orig_nickel_open(pathname, flags, mode) : orig_nickel_open(pathname, flags);
}

extern "C" int hook_nickel_openat64(int dirfd, const char *pathname, int flags, ...) {
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = static_cast<mode_t>(va_arg(ap, int));
        va_end(ap);
    }
    if ((flags & O_ACCMODE) == O_RDONLY && isTargetEpub(pathname)) {
        ensureBionicInPlace(pathname);
    }
    if (!orig_nickel_openat64) return -1;
    return (flags & O_CREAT) ? orig_nickel_openat64(dirfd, pathname, flags, mode) : orig_nickel_openat64(dirfd, pathname, flags);
}

static int bionickobo_init() {
    return 0;
}

static struct nh_info bionickobo_info = {
    .name           = "BionicKobo",
    .desc           = "Bionic reading typography mod for Kobo EPUB",
    .uninstall_flag = "/mnt/onboard/.adds/bionickobo/uninstall",
};

static struct nh_hook bionickobo_hooks[] = {
    { .sym = "_ZN5QFile4openE6QFlagsIN13QIODeviceBase12OpenModeFlagEE", .sym_new = "hook_qfile_open", .lib = "libnickel.so", .out = nh_symoutptr(orig_qfile_open), .desc = "Hook QFile::open" },
    { .sym = "fopen", .sym_new = "hook_rmsdk_fopen", .lib = "librmsdk.so", .out = nh_symoutptr(orig_rmsdk_fopen), .desc = "Hook rmsdk fopen" },
    { .sym = "open", .sym_new = "hook_rmsdk_open", .lib = "librmsdk.so", .out = nh_symoutptr(orig_rmsdk_open), .desc = "Hook rmsdk open" },
    { .sym = "fopen", .sym_new = "hook_nickel_fopen", .lib = "libnickel.so", .out = nh_symoutptr(orig_nickel_fopen), .desc = "Hook nickel fopen" },
    { .sym = "open64", .sym_new = "hook_nickel_open64", .lib = "libnickel.so", .out = nh_symoutptr(orig_nickel_open64), .desc = "Hook nickel open64" },
    { .sym = "open", .sym_new = "hook_nickel_open", .lib = "libnickel.so", .out = nh_symoutptr(orig_nickel_open), .desc = "Hook nickel open" },
    { .sym = "openat64", .sym_new = "hook_nickel_openat64", .lib = "libnickel.so", .out = nh_symoutptr(orig_nickel_openat64), .desc = "Hook nickel openat64" },
    {0},
};

static struct nh_dlsym bionickobo_dlsyms[] = {
    { .name = "zip_open", .out = nh_symoutptr(fn_zip_open) },
    { .name = "zip_get_num_files", .out = nh_symoutptr(fn_zip_get_num_files) },
    { .name = "zip_stat_init", .out = nh_symoutptr(fn_zip_stat_init) },
    { .name = "zip_stat_index", .out = nh_symoutptr(fn_zip_stat_index) },
    { .name = "zip_fopen_index", .out = nh_symoutptr(fn_zip_fopen_index) },
    { .name = "zip_fread", .out = nh_symoutptr(fn_zip_fread) },
    { .name = "zip_fclose", .out = nh_symoutptr(fn_zip_fclose) },
    { .name = "zip_close", .out = nh_symoutptr(fn_zip_close) },
    { .name = "zlibVersion", .out = nh_symoutptr(fn_zlibVersion) },
    { .name = "crc32", .out = nh_symoutptr(fn_crc32) },
    { .name = "deflateInit2_", .out = nh_symoutptr(fn_deflateInit2_) },
    { .name = "deflate", .out = nh_symoutptr(fn_deflate) },
    { .name = "deflateEnd", .out = nh_symoutptr(fn_deflateEnd) },
    {0},
};

NickelHook(
    .init  = &bionickobo_init,
    .info  = &bionickobo_info,
    .hook  = bionickobo_hooks,
    .dlsym = bionickobo_dlsyms,
)
