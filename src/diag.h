#pragma once
#include <string>

// Diagnostics log. Every app start writes a new file in the logs folder, the newest 30 are kept.
void DiagOpen();
void Diag(const std::string& line);
void DiagSetJob(bool active);  // while a job runs, adb and fastboot queries are logged too
bool DiagJobActive();
std::wstring DiagFolder();
std::wstring DiagFile();
