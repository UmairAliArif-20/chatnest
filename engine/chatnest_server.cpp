#include <arpa/inet.h>
#include <csignal>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <omp.h>
#include <queue>
#include <set>
#include <string>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

#include "chatnest_core.h"

using namespace std;

// Tracks one connected client's login state, joined rooms, and outgoing messages
struct ClientInfo {
    string username;
    set<string> rooms;
    queue<string> outbox; // queued replies/broadcasts for non-blocking send
};

// Tracks an active chunked file upload
struct FileUpload {
    string id;
    string filename;
    int total_chunks;
    int last_chunk;
    string owner;
};

// Shared server state (all access is protected by #pragma omp critical(chatnest_state))
map<string, string> users;             // username -> password
map<int, ClientInfo> clients;          // client_socket -> client state
map<string, int> online_users;         // username -> client_socket
set<string> all_rooms = {"general", "campus-news", "study-group"};
map<string, vector<string>> room_messages;
map<string, vector<string>> user_inbox; // queued events for POLL
map<string, FileUpload> uploads;
queue<int> client_queue;               // pending sockets waiting for a worker thread
string data_dir = "data";

// -----------------------------------------------------------------------------
// Setup & non-blocking send helpers
// -----------------------------------------------------------------------------

// Create data folders and load saved users and room histories from disk
void load_server_data() {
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

    for (const string& room : all_rooms) {
        room_messages[room] = read_file_lines(data_dir + "/history_" + room + ".txt");
    }
}

// Send as much of a client's outbox as possible without blocking slow clients
void flush_outbox(int client_socket) {
    queue<string>& outbox = clients[client_socket].outbox;
    while (!outbox.empty()) {
        string& message = outbox.front();
        // MSG_DONTWAIT: don't wait if client is slow; MSG_NOSIGNAL: don't crash if disconnected
        int sent = send(client_socket, message.c_str(), message.size(), MSG_DONTWAIT | MSG_NOSIGNAL);

        if (sent < 0) break; // Socket would block: keep remaining messages for later
        if (sent < (int)message.size()) {
            message.erase(0, sent);
            break;
        }
        outbox.pop();
    }
}

// Queue a newline-terminated message and try sending it right away
void enqueue_reply(int client_socket, const string& message) {
    if (clients.count(client_socket)) {
        clients[client_socket].outbox.push(message + "\n");
        flush_outbox(client_socket);
    }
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

string cmd_login(int client_socket, const string& line, string& current_user) {
    vector<string> parts = split_tokens(line, 3);
    if (parts.size() < 3) return "ERR Usage: LOGIN <user> <pass>";

    string username = parts[1];
    string password = parts[2];

    if (!users.count(username) || users[username] != password) {
        return "ERR Invalid credentials";
    }

    current_user = username;
    online_users[current_user] = client_socket;
    clients[client_socket].rooms.insert("general");
    return "OK Logged in as " + current_user + " (worker thread " + to_string(omp_get_thread_num()) + ")";
}

string cmd_rooms() {
    string reply = "ROOMS";
    for (const string& room : all_rooms) {
        reply += " " + room;
    }
    return reply;
}

string cmd_online() {
    string reply = "ONLINE";
    for (const auto& entry : online_users) {
        reply += " " + entry.first;
    }
    return reply;
}

string cmd_join(int client_socket, const string& line) {
    vector<string> parts = split_tokens(line, 2);
    if (parts.size() < 2) return "ERR Usage: JOIN <room>";

    string room = parts[1];
    all_rooms.insert(room);
    clients[client_socket].rooms.insert(room);

    if (!room_messages.count(room)) {
        room_messages[room] = read_file_lines(data_dir + "/history_" + room + ".txt");
    }
    return "OK Joined " + room;
}

string cmd_message(int sender_socket, const string& line, const string& current_user) {
    vector<string> parts = split_tokens(line, 3);
    if (parts.size() < 3) return "ERR Usage: MSG <room> <text>";

    string room = parts[1];
    string text = parts[2];
    string entry = "[" + room + "] " + current_user + ": " + text;

    all_rooms.insert(room);
    room_messages[room].push_back(entry);
    append_file_line(data_dir + "/history_" + room + ".txt", entry);

    // Broadcast to all other clients currently in this room without blocking
    for (auto& client : clients) {
        int target_socket = client.first;
        ClientInfo& info = client.second;
        if (target_socket != sender_socket && info.rooms.count(room)) {
            enqueue_reply(target_socket, "BROADCAST " + entry);
            if (!info.username.empty()) {
                user_inbox[info.username].push_back("NOTIFY " + entry);
            }
        }
    }
    return "OK Message sent";
}

string cmd_private_message(const string& line, const string& current_user) {
    vector<string> parts = split_tokens(line, 3);
    if (parts.size() < 3) return "ERR Usage: PM <user> <text>";

    string recipient = parts[1];
    string text = parts[2];

    if (!users.count(recipient)) return "ERR Recipient not found";

    string entry = "[PM " + current_user + "->" + recipient + "] " + text;
    append_file_line(data_dir + "/pm_history.txt", entry);
    user_inbox[recipient].push_back("PM_RECV " + entry);
    user_inbox[current_user].push_back("PM_SENT " + entry);

    if (online_users.count(recipient)) {
        enqueue_reply(online_users[recipient], "PM_RECV " + entry);
    }
    return "OK PM sent";
}

string cmd_history(const string& line) {
    vector<string> parts = split_tokens(line, 2);
    string room = "general";
    if (parts.size() >= 2) {
        room = parts[1];
    }

    string reply = "HISTORY";
    for (const string& message : room_messages[room]) {
        reply += "\t" + message;
    }
    return reply;
}

string cmd_poll(const string& current_user) {
    string reply = "EVENTS";
    for (const string& event : user_inbox[current_user]) {
        reply += "\t" + event;
    }
    user_inbox[current_user].clear();
    return reply;
}

string cmd_file_start(const string& line, const string& current_user) {
    vector<string> parts = split_tokens(line, 5);
    if (parts.size() < 4) return "ERR Usage: FILE_START <id> <filename> <total_chunks> [room]";

    string file_id = parts[1];
    string filename = parts[2];
    int total_chunks = atoi(parts[3].c_str());

    if (total_chunks <= 0) return "ERR Invalid chunk count";

    if (!uploads.count(file_id)) {
        uploads[file_id] = {file_id, filename, total_chunks, -1, current_user};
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

    FileUpload& upload = uploads[file_id];
    return "OK NEXT_CHUNK " + to_string(upload.last_chunk + 1) + " " + to_string(upload.total_chunks);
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

    FileUpload& upload = uploads[file_id];
    if (chunk_index == upload.last_chunk + 1) {
        string path = data_dir + "/uploads/" + file_id + "_" + upload.filename;
        ofstream file(path, ios::app);
        file << chunk_data;
        upload.last_chunk = chunk_index;
    }
    return "OK CHUNK_ACK " + to_string(chunk_index) + "/" + to_string(upload.total_chunks);
}

string cmd_file_list() {
    string reply = "FILES";
    for (const auto& entry : uploads) {
        const FileUpload& upload = entry.second;
        reply += "\t" + upload.id + "|" + upload.filename + "|" + upload.owner + "|"
               + to_string(upload.last_chunk + 1) + "/" + to_string(upload.total_chunks);
    }
    return reply;
}

string cmd_file_get(const string& line) {
    vector<string> parts = split_tokens(line, 2);
    if (parts.size() < 2) return "ERR File not found";

    string file_id = parts[1];
    if (!uploads.count(file_id)) return "ERR File not found";

    string path = data_dir + "/uploads/" + file_id + "_" + uploads[file_id].filename;
    ifstream in_file(path);
    string content;
    char ch;
    while (in_file.get(ch)) {
        content += ch;
    }
    return "FILE_DATA " + content;
}

// -----------------------------------------------------------------------------
// Command router & client connection handler
// -----------------------------------------------------------------------------

// Run one command safely inside the shared state critical section
string handle_command(int client_socket, const string& raw_line) {
    string line = trim_line(raw_line);
    if (line.empty()) return "ERR Empty command";

    string cmd = split_tokens(line, 2)[0];
    string response = "ERR Unknown command";

    #pragma omp critical(chatnest_state)
    {
        string& current_user = clients[client_socket].username;

        if (cmd == "SIGNUP") {
            response = cmd_signup(line);
        } else if (cmd == "LOGIN") {
            response = cmd_login(client_socket, line, current_user);
        } else if (current_user.empty()) {
            response = "ERR Please login first";
        } else if (cmd == "ROOMS") {
            response = cmd_rooms();
        } else if (cmd == "ONLINE") {
            response = cmd_online();
        } else if (cmd == "JOIN") {
            response = cmd_join(client_socket, line);
        } else if (cmd == "MSG") {
            response = cmd_message(client_socket, line, current_user);
        } else if (cmd == "PM") {
            response = cmd_private_message(line, current_user);
        } else if (cmd == "HISTORY") {
            response = cmd_history(line);
        } else if (cmd == "POLL") {
            response = cmd_poll(current_user);
        } else if (cmd == "FILE_START") {
            response = cmd_file_start(line, current_user);
        } else if (cmd == "FILE_STATUS") {
            response = cmd_file_status(line);
        } else if (cmd == "FILE_CHUNK") {
            response = cmd_file_chunk(line);
        } else if (cmd == "FILE_LIST") {
            response = cmd_file_list();
        } else if (cmd == "FILE_GET") {
            response = cmd_file_get(line);
        }
    }
    return response;
}

// Clean up client state and close their socket when they leave
void disconnect_client(int client_socket) {
    #pragma omp critical(chatnest_state)
    {
        string username = clients[client_socket].username;
        if (!username.empty() && online_users[username] == client_socket) {
            online_users.erase(username);
        }
        clients.erase(client_socket);
    }
    close(client_socket);
}

// Handle all requests from one connected client on a worker thread
void handle_client(int client_socket) {
    #pragma omp critical(chatnest_state)
    {
        clients[client_socket] = {"", {}, {}};
    }

    char chunk[8192];
    string buffer_text;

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
                string bye = "OK Bye\n";
                send(client_socket, bye.c_str(), bye.size(), MSG_NOSIGNAL);
                disconnect_client(client_socket);
                return;
            }

            string reply = handle_command(client_socket, line);
            #pragma omp critical(chatnest_state)
            {
                enqueue_reply(client_socket, reply);
            }
        }
    }

    disconnect_client(client_socket);
}

// -----------------------------------------------------------------------------
// Server startup & OpenMP thread pool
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
    listen(server_socket, 128);
    return server_socket;
}

int main(int argc, char* argv[]) {
    signal(SIGPIPE, SIG_IGN); // Prevent crashes if a client disconnects mid-send

    int port = 9090;
    int num_threads = 4;
    if (argc >= 2) port = atoi(argv[1]);
    if (argc >= 3) num_threads = atoi(argv[2]);
    if (argc >= 4) data_dir = argv[3];

    if (num_threads < 2) num_threads = 2; // 1 accept thread + at least 1 worker thread
    load_server_data();

    int server_socket = start_server(port);
    if (server_socket < 0) {
        cerr << "Bind failed on port " << port << endl;
        return 1;
    }

    omp_set_num_threads(num_threads);

    cout << "[Parallel ChatNest] Listening on port " << port
         << " with " << num_threads << " OpenMP threads" << endl;

    // Thread 0 accepts new connections; all other threads serve clients from the queue
    #pragma omp parallel shared(server_socket, client_queue)
    {
        int thread_id = omp_get_thread_num();

        if (thread_id == 0) {
            while (true) {
                int client_socket = accept(server_socket, nullptr, nullptr);
                if (client_socket < 0) continue;

                #pragma omp critical(queue_lock)
                {
                    client_queue.push(client_socket);
                }
            }
        } else {
            while (true) {
                int client_socket = -1;

                #pragma omp critical(queue_lock)
                {
                    if (!client_queue.empty()) {
                        client_socket = client_queue.front();
                        client_queue.pop();
                    }
                }

                if (client_socket >= 0) {
                    handle_client(client_socket);
                } else {
                    usleep(5000); // wait briefly before checking the queue again
                }
            }
        }
    }

    close(server_socket);
    return 0;
}
