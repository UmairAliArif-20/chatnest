#include <arpa/inet.h>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <string>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

#include "chatnest_core.h"

using namespace std;

// Stores info about a file currently being uploaded in chunks
struct FileUpload {
    string filename;
    int last_chunk;
};

// Server data stored in memory
map<string, string> users;       // username -> password
map<string, FileUpload> uploads; // file_id  -> upload progress
string data_dir = "data";

// -----------------------------------------------------------------------------
// Helper functions
// -----------------------------------------------------------------------------

// Create data folders and load saved users from data/users.txt
void load_users() {
    ensure_dir(data_dir);
    ensure_dir(data_dir + "/uploads");

    for (const string& line : read_file_lines(data_dir + "/users.txt")) {
        vector<string> parts = split_tokens(line, 2);
        if (parts.size() == 2) {
            string username = parts[0];
            string password = parts[1];
            users[username] = password;
        }
    }
}

// Send one line of text back to the client
void send_reply(int client_socket, const string& message) {
    string out = message + "\n";
    send(client_socket, out.c_str(), out.size(), 0);
}

// -----------------------------------------------------------------------------
// Basic app functions (one for each command)
// -----------------------------------------------------------------------------

string cmd_signup(const string& line) {
    vector<string> parts = split_tokens(line, 3);
    if (parts.size() < 3) return "ERR Usage: SIGNUP <user> <pass>";

    string username = parts[1];
    string password = parts[2];

    if (users.count(username)) return "ERR User already exists";

    users[username] = password;
    append_file_line(data_dir + "/users.txt", username + " " + password);
    return "OK Signed up";
}

string cmd_login(const string& line, string& current_user) {
    vector<string> parts = split_tokens(line, 3);
    if (parts.size() < 3) return "ERR Usage: LOGIN <user> <pass>";

    string username = parts[1];
    string password = parts[2];

    if (!users.count(username) || users[username] != password) {
        return "ERR Invalid credentials";
    }

    current_user = username;
    return "OK Logged in as " + current_user;
}

string cmd_join(const string& line, string& current_room) {
    vector<string> parts = split_tokens(line, 2);
    if (parts.size() < 2) return "ERR Usage: JOIN <room>";

    current_room = parts[1];
    return "OK Joined " + current_room;
}

string cmd_message(const string& line, const string& current_user) {
    vector<string> parts = split_tokens(line, 3);
    if (parts.size() < 3) return "ERR Usage: MSG <room> <text>";

    string room = parts[1];
    string text = parts[2];

    string entry = "[" + room + "] " + current_user + ": " + text;
    append_file_line(data_dir + "/history_" + room + ".txt", entry);
    return "OK Message saved";
}

string cmd_private_message(const string& line, const string& current_user) {
    vector<string> parts = split_tokens(line, 3);
    if (parts.size() < 3) return "ERR Usage: PM <user> <text>";

    string recipient = parts[1];
    string text = parts[2];

    string entry = "[PM " + current_user + "->" + recipient + "] " + text;
    append_file_line(data_dir + "/pm_history.txt", entry);
    return "OK PM sent";
}

string cmd_history(const string& line, const string& current_room) {
    vector<string> parts = split_tokens(line, 2);
    string room = current_room;
    if (parts.size() >= 2) {
        room = parts[1];
    }

    string reply = "HISTORY";
    for (const string& msg : read_file_lines(data_dir + "/history_" + room + ".txt")) {
        reply += " | " + msg;
    }
    return reply;
}

string cmd_file_start(const string& line) {
    vector<string> parts = split_tokens(line, 4);
    if (parts.size() < 4) return "ERR Usage: FILE_START <id> <name> <total_chunks>";

    string file_id = parts[1];
    string filename = parts[2];
    int total_chunks = atoi(parts[3].c_str());

    if (total_chunks <= 0) return "ERR Invalid chunk count";

    // Create a new empty file if this upload hasn't started yet
    if (!uploads.count(file_id)) {
        uploads[file_id] = {filename, -1};
        ofstream file(data_dir + "/uploads/" + file_id + "_" + filename, ios::trunc);
    }

    int next_chunk = uploads[file_id].last_chunk + 1;
    return "OK FILE_READY " + file_id + " " + to_string(next_chunk);
}

string cmd_file_status(const string& line) {
    vector<string> parts = split_tokens(line, 2);
    if (parts.size() < 2) return "ERR File not found";

    string file_id = parts[1];
    if (!uploads.count(file_id)) return "ERR File not found";

    int next_chunk = uploads[file_id].last_chunk + 1;
    return "OK NEXT_CHUNK " + to_string(next_chunk);
}

string cmd_file_chunk(const string& line) {
    vector<string> parts = split_tokens(line, 5);
    if (parts.size() < 5) return "ERR Usage: FILE_CHUNK <id> <idx> <checksum> <payload>";

    string file_id = parts[1];
    int chunk_index = atoi(parts[2].c_str());
    string expected_checksum = parts[3];
    string chunk_data = parts[4];

    if (!uploads.count(file_id)) return "ERR Unknown file id";
    if (checksum_hex(chunk_data) != expected_checksum) return "ERR Checksum mismatch";

    // Only write the chunk if it is the exact next one we are waiting for
    FileUpload& upload = uploads[file_id];
    if (chunk_index == upload.last_chunk + 1) {
        string path = data_dir + "/uploads/" + file_id + "_" + upload.filename;
        ofstream file(path, ios::app);
        file << chunk_data;
        upload.last_chunk = chunk_index;
    }

    return "OK CHUNK_ACK " + to_string(chunk_index);
}

// -----------------------------------------------------------------------------
// Command router & client connection handler
// -----------------------------------------------------------------------------

// Decide which function should handle the client's command
string handle_command(const string& raw_line, string& current_user, string& current_room) {
    string line = trim_line(raw_line);
    if (line.empty()) return "ERR Empty command";

    string cmd = split_tokens(line, 2)[0];

    // Anyone can sign up or log in
    if (cmd == "SIGNUP") return cmd_signup(line);
    if (cmd == "LOGIN")  return cmd_login(line, current_user);

    // Everything below requires the user to be logged in first
    if (current_user.empty()) return "ERR Please login first";

    if (cmd == "JOIN")        return cmd_join(line, current_room);
    if (cmd == "MSG")         return cmd_message(line, current_user);
    if (cmd == "PM")          return cmd_private_message(line, current_user);
    if (cmd == "HISTORY")     return cmd_history(line, current_room);
    if (cmd == "FILE_START")  return cmd_file_start(line);
    if (cmd == "FILE_STATUS") return cmd_file_status(line);
    if (cmd == "FILE_CHUNK")  return cmd_file_chunk(line);

    return "ERR Unknown command";
}

// Handle one connected client from start to finish
void handle_client(int client_socket) {
    string current_user = "";
    string current_room = "general";
    string buffer_text;
    char chunk[8192];

    while (true) {
        int bytes_read = recv(client_socket, chunk, sizeof(chunk) - 1, 0);
        if (bytes_read <= 0) break; // Client disconnected

        chunk[bytes_read] = '\0';
        buffer_text += chunk;

        // Process every complete line ending with '\n'
        while (true) {
            int newline_pos = (int)buffer_text.find('\n');
            if (newline_pos < 0) break;

            string line = buffer_text.substr(0, newline_pos);
            buffer_text.erase(0, newline_pos + 1);

            if (trim_line(line) == "QUIT") {
                send_reply(client_socket, "OK Bye");
                close(client_socket);
                return;
            }

            string reply = handle_command(line, current_user, current_room);
            send_reply(client_socket, reply);
        }
    }

    close(client_socket);
}

// -----------------------------------------------------------------------------
// Server startup
// -----------------------------------------------------------------------------

int start_server(int port) {
    // 1. Create a TCP socket
    int server_socket = socket(AF_INET, SOCK_STREAM, 0);
    if (server_socket < 0) return -1;

    // 2. Allow reusing the port right after restarting the server
    int reuse = 1;
    setsockopt(server_socket, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

    // 3. Bind the socket to the chosen port on all local network interfaces
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    address.sin_port = htons(port);

    if (bind(server_socket, (sockaddr*)&address, sizeof(address)) < 0) {
        close(server_socket);
        return -1;
    }

    // 4. Start listening for incoming connections
    listen(server_socket, 16);
    return server_socket;
}

int main(int argc, char* argv[]) {
    int port = 9091;
    if (argc >= 2) port = atoi(argv[1]);
    if (argc >= 3) data_dir = argv[2];

    load_users();

    int server_socket = start_server(port);
    if (server_socket < 0) {
        cerr << "Bind failed on port " << port << endl;
        return 1;
    }

    cout << "[Serial ChatNest] Listening on port " << port << endl;

    // Handle one client at a time (serial)
    while (true) {
        int client_socket = accept(server_socket, nullptr, nullptr);
        if (client_socket >= 0) {
            handle_client(client_socket);
        }
    }

    close(server_socket);
    return 0;
}
