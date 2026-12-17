#include "sha256.h"

#include <windows.h>
#include <bcrypt.h>

#include <vector>

std::string Sha256File(const std::wstring& path, const std::function<void(uint64_t)>& onProgress,
                       const std::atomic<bool>* cancel) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (f == INVALID_HANDLE_VALUE) return {};
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    std::string result;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 &&
        BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0) {
        std::vector<unsigned char> buf(4 << 20);
        DWORD n = 0;
        uint64_t done = 0;
        bool ok = true;
        while (ReadFile(f, buf.data(), (DWORD)buf.size(), &n, nullptr) && n > 0) {
            if (cancel && *cancel) {
                ok = false;
                break;
            }
            BCryptHashData(hash, buf.data(), n, 0);
            done += n;
            if (onProgress) onProgress(done);
        }
        unsigned char digest[32];
        if (ok && BCryptFinishHash(hash, digest, 32, 0) == 0) {
            static const char* hex = "0123456789abcdef";
            for (unsigned char c : digest) {
                result += hex[c >> 4];
                result += hex[c & 15];
            }
        }
    }
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(f);
    return result;
}
