#pragma once

// The only place the version is set. Read by the app, app.rc and CMakeLists.txt (release file name).
#define APP_VERSION_MAJOR 1
#define APP_VERSION_MINOR 1
#define APP_VERSION_PATCH 3
#define APP_VERSION_STR "1.1.3"

#ifndef RC_INVOKED
inline const char* kAppVersion = APP_VERSION_STR;
#endif
