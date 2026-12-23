#pragma once

// Differences between the two hosts the flasher runs on: a Windows PC, or an Android device with the phone on its USB port.
#ifdef __ANDROID__
#define SEP L"/"
#define THIS_PC "this device"
#define THIS_PHONE "the connected phone"  // "this phone" could also mean the device the app runs on
#define THIS_PHONE_CAP "The connected phone"
inline constexpr bool kMobile = true;
#else
#define SEP L"\\"
#define THIS_PC "this PC"
#define THIS_PHONE "this phone"
#define THIS_PHONE_CAP "This phone"
inline constexpr bool kMobile = false;
#endif
