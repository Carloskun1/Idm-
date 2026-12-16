#pragma once

#include <string>
#include <vector>

namespace dcm {

struct DiagItem {
    std::string name;
    bool ok = false;
    std::string detail;
};

std::vector<DiagItem> runSystemDiagnostics(const std::string& dataDirPath,
                                           const std::string& downloadDirPath,
                                           const std::string& logPath,
                                           const std::string& dbPath);
int diagnosticsPassed(const std::vector<DiagItem>& items);
std::string diagnosticsSummary(const std::vector<DiagItem>& items);

} // namespace dcm
