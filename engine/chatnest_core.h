#ifndef CHATNEST_CORE_H
#define CHATNEST_CORE_H

#include <cstdio>
#include <fstream>
#include <string>
#include <sys/stat.h>
#include <vector>

using namespace std;

// -----------------------------------------------------------------------------
// Checksum helpers (used to verify file chunks)
// -----------------------------------------------------------------------------

// Compute a 32-bit FNV-1a hash of the given text
inline unsigned int compute_checksum(const string& data) {
    unsigned int hash = 2166136261u;
    for (int i = 0; i < (int)data.size(); i++) {
        unsigned char ch = (unsigned char)data[i];
        hash = hash ^ ch;
        hash = hash * 16777619u;
    }
    return hash;
}

// Format a 32-bit number as an 8-character lowercase hex string
inline string to_hex(unsigned int value) {
    char hex_text[16];
    snprintf(hex_text, sizeof(hex_text), "%08x", value);
    return string(hex_text);
}

// Compute the 8-character hex checksum of the given text
inline string checksum_hex(const string& data) {
    return to_hex(compute_checksum(data));
}

// -----------------------------------------------------------------------------
// Text & command parsing helpers
// -----------------------------------------------------------------------------

// Remove '\n' and '\r' from the end of a line
inline string trim_line(const string& text) {
    int end = (int)text.size();
    while (end > 0 && (text[end - 1] == '\n' || text[end - 1] == '\r')) {
        end--;
    }
    return text.substr(0, end);
}

// Split a line by spaces into at most `max_parts` pieces.
// Example: split_tokens("MSG general hello world", 3) -> ["MSG", "general", "hello world"]
inline vector<string> split_tokens(const string& line, int max_parts) {
    vector<string> parts;
    int i = 0;
    int len = (int)line.size();

    // Collect the first (max_parts - 1) single words
    while ((int)parts.size() < max_parts - 1 && i < len) {
        while (i < len && line[i] == ' ') i++; // skip spaces
        if (i >= len) break;

        int start = i;
        while (i < len && line[i] != ' ') i++; // read one word
        parts.push_back(line.substr(start, i - start));
    }

    // Put the rest of the line into the last piece
    while (i < len && line[i] == ' ') i++;
    if (i < len) {
        parts.push_back(line.substr(i));
    }

    return parts;
}

// -----------------------------------------------------------------------------
// File & directory helpers
// -----------------------------------------------------------------------------

// Create a folder if it does not already exist
inline void ensure_dir(const string& folder_path) {
    mkdir(folder_path.c_str(), 0755);
}

// Add one line to the end of a file
inline void append_file_line(const string& file_path, const string& line) {
    ofstream out_file(file_path, ios::app);
    if (out_file.is_open()) {
        out_file << line << "\n";
    }
}

// Read all non-empty lines from a file
inline vector<string> read_file_lines(const string& file_path) {
    vector<string> lines;
    ifstream in_file(file_path);
    string line;

    while (getline(in_file, line)) {
        if (!line.empty()) {
            lines.push_back(line);
        }
    }
    return lines;
}

#endif
