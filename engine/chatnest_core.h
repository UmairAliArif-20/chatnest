#ifndef CHATNEST_CORE_H
#define CHATNEST_CORE_H

#include <string>
#include <vector>
#include <sstream>
#include <fstream>
#include <iomanip>
#include <cstdint>
#include <sys/stat.h>

// Simple 32-bit FNV-1a checksum for verifying each file chunk
inline uint32_t compute_checksum(const std::string& data) {
    uint32_t hash = 2166136261u;
    for (size_t i = 0; i < data.size(); i++) {
        hash ^= static_cast<unsigned char>(data[i]);
        hash *= 16777619u;
    }
    return hash;
}

inline std::string checksum_hex(const std::string& data) {
    std::ostringstream oss;
    oss << std::hex << std::setw(8) << std::setfill('0') << compute_checksum(data);
    return oss.str();
}

inline std::string trim_line(const std::string& s) {
    size_t end = s.size();
    while (end > 0 && (s[end - 1] == '\n' || s[end - 1] == '\r')) {
        end--;
    }
    return s.substr(0, end);
}

inline std::vector<std::string> split_tokens(const std::string& line, int max_parts) {
    std::vector<std::string> parts;
    std::istringstream iss(line);
    std::string word;
    int count = 0;
    while (count < max_parts - 1 && iss >> word) {
        parts.push_back(word);
        count++;
    }
    std::string rest;
    std::getline(iss, rest);
    if (!rest.empty() && rest[0] == ' ') rest.erase(0, 1);
    if (!rest.empty()) parts.push_back(rest);
    return parts;
}

inline void ensure_dir(const std::string& path) {
    mkdir(path.c_str(), 0755);
}

inline void append_file_line(const std::string& filepath, const std::string& line) {
    std::ofstream out(filepath, std::ios::app);
    if (out.is_open()) {
        out << line << "\n";
    }
}

inline std::vector<std::string> read_file_lines(const std::string& filepath) {
    std::vector<std::string> lines;
    std::ifstream in(filepath);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty()) lines.push_back(line);
    }
    return lines;
}

#endif
