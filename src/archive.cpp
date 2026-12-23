#include "archive.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>

#include "host.h"
#include "miniz.h"
#include "util.h"

namespace {

struct Volume {
    FILE* f = nullptr;
    uint64_t start = 0, size = 0;
};

struct Spanned {
    std::vector<Volume> vols;
    uint64_t total = 0;
    ~Spanned() {
        for (auto& v : vols)
            if (v.f) fclose(v.f);
    }
};

size_t ReadSpanned(void* opaque, mz_uint64 ofs, void* buf, size_t n) {
    auto* s = (Spanned*)opaque;
    size_t done = 0;
    char* out = (char*)buf;
    while (done < n) {
        uint64_t pos = ofs + done;
        if (pos >= s->total) break;
        Volume* v = nullptr;
        for (auto& x : s->vols)
            if (pos >= x.start && pos < x.start + x.size) v = &x;
        if (!v) break;
        uint64_t inVol = pos - v->start;
        size_t chunk = (size_t)std::min<uint64_t>(n - done, v->size - inVol);
        if (_fseeki64(v->f, (long long)inVol, SEEK_SET) != 0) break;
        size_t r = fread(out + done, 1, chunk, v->f);
        done += r;
        if (r != chunk) break;
    }
    return done;
}

struct Sink {
    HANDLE f;
    uint64_t done = 0, total = 0;
    const std::string* name;
    const std::function<void(const std::string&, uint64_t, uint64_t)>* onProgress;
    const std::atomic<bool>* cancel;
};

size_t WriteSink(void* opaque, mz_uint64, const void* buf, size_t n) {
    auto* s = (Sink*)opaque;
    if (*s->cancel) return 0;
    DWORD w = 0;
    if (!WriteFile(s->f, buf, (DWORD)n, &w, nullptr) || w != n) return 0;
    s->done += n;
    if (*s->onProgress) (*s->onProgress)(*s->name, s->done, s->total);
    return n;
}

bool OpenSpanned(const std::vector<std::wstring>& volumes, Spanned& s, std::string& error) {
    for (auto& p : volumes) {
        Volume v;
        if (_wfopen_s(&v.f, p.c_str(), L"rb") != 0 || !v.f) {
            error = "Cannot open " + Narrow(p);
            return false;
        }
        v.size = FileSize(p);
        v.start = s.total;
        s.total += v.size;
        s.vols.push_back(v);
    }
    return true;
}

bool PlainEntry(const std::string& n) {
    return !n.empty() && n.find_first_of("/\\:") == std::string::npos && n != "." && n != "..";
}

}  // namespace

bool ExtractArchive(const std::vector<std::wstring>& volumes, const std::vector<std::string>& wanted,
                    const std::wstring& destDir,
                    const std::function<void(const std::string&, uint64_t, uint64_t)>& onProgress,
                    const std::atomic<bool>& cancel, std::string& error) {
    Spanned s;
    if (!OpenSpanned(volumes, s, error)) return false;
    mz_zip_archive zip{};
    zip.m_pRead = ReadSpanned;
    zip.m_pIO_opaque = &s;
    if (!mz_zip_reader_init(&zip, s.total, 0)) {
        error = "The package is damaged. Delete it and download again.";
        return false;
    }
    bool ok = true;
    mz_uint count = mz_zip_reader_get_num_files(&zip);
    for (mz_uint i = 0; i < count && ok; i++) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&zip, i, &st) || st.m_is_directory) continue;
        std::string name = st.m_filename;
        bool want = false;
        for (auto& w : wanted)
            if (w == name) want = true;
        if (!want) continue;
        if (!PlainEntry(name)) {
            error = "The package contains an unexpected path: " + name;
            ok = false;
            break;
        }
        std::wstring out = destDir + SEP + Widen(name);
        HANDLE f = CreateFileW(out.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE) {
            error = "Cannot write " + name;
            ok = false;
            break;
        }
        Sink sink{f, 0, st.m_uncomp_size, &name, &onProgress, &cancel};
        if (!mz_zip_reader_extract_to_callback(&zip, i, WriteSink, &sink, 0)) {
            error = cancel ? "Cancelled" : "Could not unpack " + name + ". The disk may be full.";
            ok = false;
        }
        CloseHandle(f);
        if (!ok) DeleteFileW(out.c_str());
    }
    mz_zip_reader_end(&zip);
    return ok;
}

bool ListArchive(const std::wstring& zipPath, std::vector<std::string>& names, std::string& error) {
    Spanned s;
    if (!OpenSpanned({zipPath}, s, error)) return false;
    mz_zip_archive zip{};
    zip.m_pRead = ReadSpanned;
    zip.m_pIO_opaque = &s;
    if (!mz_zip_reader_init(&zip, s.total, 0)) {
        error = "Not a ZIP file";
        return false;
    }
    mz_uint count = mz_zip_reader_get_num_files(&zip);
    for (mz_uint i = 0; i < count; i++) {
        mz_zip_archive_file_stat st;
        if (mz_zip_reader_file_stat(&zip, i, &st) && !st.m_is_directory) names.push_back(st.m_filename);
    }
    mz_zip_reader_end(&zip);
    return true;
}

bool ReadArchiveEntry(const std::wstring& zipPath, const std::string& name, std::string& out, std::string& error) {
    Spanned s;
    if (!OpenSpanned({zipPath}, s, error)) return false;
    mz_zip_archive zip{};
    zip.m_pRead = ReadSpanned;
    zip.m_pIO_opaque = &s;
    if (!mz_zip_reader_init(&zip, s.total, 0)) {
        error = "Not a ZIP file";
        return false;
    }
    bool ok = false;
    int idx = mz_zip_reader_locate_file(&zip, name.c_str(), nullptr, 0);
    if (idx >= 0) {
        size_t size = 0;
        void* data = mz_zip_reader_extract_to_heap(&zip, (mz_uint)idx, &size, 0);
        if (data && size < (1 << 20)) {
            out.assign((const char*)data, size);
            ok = true;
        }
        if (data) mz_free(data);
    }
    if (!ok) error = name + " not found in the package";
    mz_zip_reader_end(&zip);
    return ok;
}

bool JoinVolumes(const std::vector<std::wstring>& volumes, const std::wstring& dest,
                 const std::function<void(uint64_t, uint64_t)>& onProgress, const std::atomic<bool>& cancel,
                 std::string& error) {
    uint64_t total = 0, done = 0;
    for (auto& v : volumes) total += FileSize(v);
    HANDLE out = CreateFileW(dest.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE) {
        error = "Cannot write " + Narrow(dest);
        return false;
    }
    std::vector<char> buf(4 << 20);
    bool ok = true;
    for (auto& v : volumes) {
        HANDLE in = CreateFileW(v.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (in == INVALID_HANDLE_VALUE) {
            error = "Cannot open " + Narrow(v);
            ok = false;
            break;
        }
        DWORD n = 0;
        while (ok && ReadFile(in, buf.data(), (DWORD)buf.size(), &n, nullptr) && n > 0) {
            DWORD w = 0;
            if (cancel) {
                error = "Cancelled";
                ok = false;
            } else if (!WriteFile(out, buf.data(), n, &w, nullptr) || w != n) {
                error = "Disk is full";
                ok = false;
            } else {
                done += n;
                if (onProgress) onProgress(done, total);
            }
        }
        CloseHandle(in);
        if (!ok) break;
    }
    CloseHandle(out);
    if (!ok) DeleteFileW(dest.c_str());
    return ok;
}
