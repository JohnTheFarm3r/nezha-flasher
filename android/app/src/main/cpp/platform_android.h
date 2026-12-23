#pragma once
#include <jni.h>

#include <atomic>
#include <string>

struct AAssetManager;

namespace platform {

extern std::string filesDir, libraryDir;
extern AAssetManager* assets;
extern std::atomic<bool> needsUsbAccess;

void SetPicked(const std::string& path);  // result of the file picker, empty when cancelled
void DeliverPicked();                     // on the UI thread
bool DownloadProgress(jlong handle, jlong done, jlong total);  // false to stop the download

}  // namespace platform
