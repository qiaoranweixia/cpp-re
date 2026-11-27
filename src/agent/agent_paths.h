#pragma once

#include <string>

void SetFileRoot(const std::string& root);
const std::string& FileRoot();
bool ResolveFilePath(const std::string& path, std::wstring& resolved);
void EnsureParentDirectories(const std::wstring& path);

std::string WideToUtf8(const std::wstring& text);
std::string WideToAnsi(const std::wstring& text);
std::string AnsiToUtf8(const std::string& text);
