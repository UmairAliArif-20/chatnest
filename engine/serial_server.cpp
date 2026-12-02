#include <iostream>
#include <string>
#include <vector>
#include <map>
#include <set>
#include <fstream>
#include <cstring>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include "chatnest_core.h"

using namespace std;

struct FileUpload {
    string filename;
    int total_chunks;
    int last_chunk;
    string owner;
};

map<string, string> users_db;
map<string, vector<string>> room_history;
map<string, FileUpload> uploads;
string data_dir = "data";

void load_users() {
    ensure_dir(data_dir);
    ensure_dir(data_dir + "/uploads");
    for (const string& line : read_file_lines(data_dir + "/users.txt")) {
        auto parts = split_tokens(line, 2);
        if (parts.size() == 2) users_db[parts[0]] = parts[1];
    }
}

void send_line(int sock, const string& msg) {
    string out = msg + "\n";
    send(sock, out.c_str(), out.size(), 0);
}

string handle_command(const string& raw, string& current_user, string& current_room) {
    string line = trim_line(raw);
    if (line.empty()) return "ERR Empty command";

    auto cmd_parts = split_tokens(line, 2);
    string cmd = cmd_parts[0];

    if (cmd == "SIGNUP") {
        auto p = split_tokens(line, 3);
        if (p.size() < 3) return "ERR Usage: SIGNUP <user> <pass>";
        if (users_db.count(p[1])) return "ERR User already exists";
        users_db[p[1]] = p[2];
        append_file_line(data_dir + "/users.txt", p[1] + " " + p[2]);
        return "OK Signed up";
    }
    if (cmd == "LOGIN") {
        auto p = split_tokens(line, 3);
        if (p.size() < 3) return "ERR Usage: LOGIN <user> <pass>";
        if (!users_db.count(p[1]) || users_db[p[1]] != p[2]) return "ERR Invalid credentials";
        current_user = p[1];
        return "OK Logged in as " + current_user;
    }
    if (current_user.empty()) return "ERR Please login first";

    if (cmd == "JOIN") {
        auto p = split_tokens(line, 2);
        if (p.size() < 2) return "ERR Usage: JOIN <room>";
        current_room = p[1];
        return "OK Joined " + current_room;
    }
    if (cmd == "MSG") {
        auto p = split_tokens(line, 3);
        if (p.size() < 3) return "ERR Usage: MSG <room> <text>";
        string entry = "[" + p[1] + "] " + current_user + ": " + p[2];
        room_history[p[1]].push_back(entry);
        append_file_line(data_dir + "/history_" + p[1] + ".txt", entry);
        return "OK Message saved";
    }
    if (cmd == "PM") {
        auto p = split_tokens(line, 3);
        if (p.size() < 3) return "ERR Usage: PM <user> <text>";
        string entry = "[PM " + current_user + "->" + p[1] + "] " + p[2];
        append_file_line(data_dir + "/pm_history.txt", entry);
        return "OK PM sent";
    }
    if (cmd == "HISTORY") {
        auto p = split_tokens(line, 2);
        string room = (p.size() >= 2) ? p[1] : current_room;
        string res = "HISTORY";
        for (const string& m : read_file_lines(data_dir + "/history_" + room + ".txt")) {
            res += " | " + m;
        }
        return res;
    }
    if (cmd == "FILE_START") {
        auto p = split_tokens(line, 4);
        if (p.size() < 4) return "ERR Usage: FILE_START <id> <name> <total_chunks>";
        int total = atoi(p[3].c_str());
        if (total <= 0) return "ERR Invalid chunk count";
        if (!uploads.count(p[1])) {
            uploads[p[1]] = {p[2], total, -1, current_user};
            ofstream f(data_dir + "/uploads/" + p[1] + "_" + p[2], ios::trunc);
        }
        return "OK FILE_READY " + p[1] + " " + to_string(uploads[p[1]].last_chunk + 1);
    }
    if (cmd == "FILE_STATUS") {
        auto p = split_tokens(line, 2);
        if (p.size() < 2 || !uploads.count(p[1])) return "ERR File not found";
        return "OK NEXT_CHUNK " + to_string(uploads[p[1]].last_chunk + 1);
    }
    if (cmd == "FILE_CHUNK") {
        auto p = split_tokens(line, 5);
        if (p.size() < 5) return "ERR Usage: FILE_CHUNK <id> <idx> <checksum> <payload>";
        if (!uploads.count(p[1])) return "ERR Unknown file id";
        int idx = atoi(p[2].c_str());
        if (checksum_hex(p[4]) != p[3]) return "ERR Checksum mismatch";
        if (idx == uploads[p[1]].last_chunk + 1) {
            string path = data_dir + "/uploads/" + p[1] + "_" + uploads[p[1]].filename;
            ofstream f(path, ios::app);
            f << p[4];
            uploads[p[1]].last_chunk = idx;
        }
        return "OK CHUNK_ACK " + to_string(idx);
    }
    return "ERR Unknown command";
}

int main(int argc, char* argv[]) {
    int port = (argc >= 2) ? atoi(argv[1]) : 9091;
    if (argc >= 3) data_dir = argv[2];
    load_users();

    int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    int opt = 1;
    setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(port);

    if (bind(server_fd, (sockaddr*)&addr, sizeof(addr)) < 0) {
        cerr << "Bind failed on port " << port << endl;
        return 1;
    }
    listen(server_fd, 16);
    cout << "[Serial ChatNest] Listening on port " << port << endl;

    // Single-threaded loop: handles one client completely before accepting the next
    while (true) {
        int client_fd = accept(server_fd, nullptr, nullptr);
        if (client_fd < 0) continue;

        string user = "", room = "general";
        char buf[8192];
        string pending;
        while (true) {
            ssize_t n = recv(client_fd, buf, sizeof(buf) - 1, 0);
            if (n <= 0) break;
            buf[n] = '\0';
            pending += buf;
            size_t pos;
            while ((pos = pending.find('\n')) != string::npos) {
                string line = pending.substr(0, pos);
                pending.erase(0, pos + 1);
                if (trim_line(line) == "QUIT") {
                    send_line(client_fd, "OK Bye");
                    close(client_fd);
                    goto next_client;
                }
                string reply = handle_command(line, user, room);
                send_line(client_fd, reply);
            }
        }
        close(client_fd);
    next_client:;
    }
    close(server_fd);
    return 0;
}
