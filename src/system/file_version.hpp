#pragma once
#include <string>

namespace TaskMambler {

// The texts of a file's version resource that the application shows for processes and startup
// entries.
struct TVersionText {
    std::wstring Description, Company;
};

// Reads the file description and company of a file. Both are empty when the file has no version
// resource. Raises a shortage of memory, which says nothing about the file.
TVersionText ReadVersionText(const std::wstring& Path);

} // namespace TaskMambler
