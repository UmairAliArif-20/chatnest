#include <iostream>
#include <string>
#include <vector>
#include <map>
#include <set>
#include <queue>
#include <fstream>
#include <cstring>
#include <csignal>
#include <unistd.h>
#include <fcntl.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <omp.h>
#include "chatnest_core.h"

using namespace std;

struct ClientInfo {
    int sock;
    string username;
    set<string> rooms;
    queue<string> outbox; // per-client queue for non-blocking delivery
};

struct FileUpload {
    string id;
    string filename;
    int total_chunks;
    int last_chunk;
    string owner;
    string room;
};

// Shared server state protected with #pragma omp critical (Lab 2 & Lab 4)
map<string, string> users_db;
map<int, ClientInfo> clients;
map<string, int> online_users; // username -> sock
set<string> all_rooms = {"general", "campus-news", "study-group"};
map<string, vector<string>> room_messages;
map<string, vector<string>> user_inbox; // stores PMs & room notifications for polling clients
map<string, FileUpload> uploads;
queue<int> client_queue;
bool server_running = true;
string data_dir = "data";

void load_server_data() {
    ensure_dir(data_dir);
    ensure_dir(data_dir + "/uploads");
    for (const string& line : read_file_lines(data_dir + "/users.txt")) {
        auto p = split_tokens(line, 2);
        if (p.size() == 2) users_db[p[0]] = p[1];
    }
    for (const string& r : all_rooms) {
        room_messages[r] = read_file_lines(data_dir + "/history_" + r + ".txt");
    }
}

// Non-blocking flush of a client's outbox so one slow client never stalls room broadcasts
void flush_outbox_nonblocking(int sock) {
    while (!clients[sock].outbox.empty()) {
        string& msg = clients[sock].outbox.front();
        ssize_t sent = send(sock, msg.c_str(), msg.size(), MSG_DONTWAIT | MSG_NOSIGNAL);
        if (sent < 0) {
            // Would block (slow client): leave remaining messages in queue and move on
            break;
        }
        if (static_cast<size_t>(sent) < msg.size()) {
            msg.erase(0, sent);
            break;
        }
        clients[sock].outbox.pop();
    }
}

void enqueue_send(int sock, const string& line) {
    if (clients.count(sock)) {
        clients[sock].outbox.push(line + "\n");
        flush_outbox_nonblocking(sock);
    }
}

string process_command(int sock, const string& raw) {
    string line = trim_line(raw);
    if (line.empty()) return "ERR Empty command";

    auto first = split_tokens(line, 2);
    string cmd = first[0];
    string response = "ERR Unknown command";

    // Critical section protects shared rooms, users, and file metadata (Lab 2 & Lab 4)
    #pragma omp critical(chatnest_state)
    {
        string& uname = clients[sock].username;

        if (cmd == "SIGNUP") {
            auto p = split_tokens(line, 3);
            if (p.size() < 3) {
                response = "ERR Usage: SIGNUP <user> <pass>";
            } else if (users_db.count(p[1])) {
                response = "ERR User already exists";
            } else {
                users_db[p[1]] = p[2];
                append_file_line(data_dir + "/users.txt", p[1] + " " + p[2]);
                response = "OK Signed up";
            }
        } else if (cmd == "LOGIN") {
            auto p = split_tokens(line, 3);
            if (p.size() < 3) {
                response = "ERR Usage: LOGIN <user> <pass>";
            } else if (!users_db.count(p[1]) || users_db[p[1]] != p[2]) {
                response = "ERR Invalid credentials";
            } else {
                uname = p[1];
                online_users[uname] = sock;
                clients[sock].rooms.insert("general");
                response = "OK Logged in as " + uname + " (worker thread " + to_string(omp_get_thread_num()) + ")";
            }
        } else if (uname.empty()) {
            response = "ERR Please login first";
        } else if (cmd == "ROOMS") {
            response = "ROOMS";
            for (const string& r : all_rooms) response += " " + r;
        } else if (cmd == "ONLINE") {
            response = "ONLINE";
            for (const auto& kv : online_users) response += " " + kv.first;
        } else if (cmd == "JOIN") {
            auto p = split_tokens(line, 2);
            if (p.size() < 2) {
                response = "ERR Usage: JOIN <room>";
            } else {
                all_rooms.insert(p[1]);
                clients[sock].rooms.insert(p[1]);
                if (!room_messages.count(p[1])) {
                    room_messages[p[1]] = read_file_lines(data_dir + "/history_" + p[1] + ".txt");
                }
                response = "OK Joined " + p[1];
            }
        } else if (cmd == "MSG") {
            auto p = split_tokens(line, 3);
            if (p.size() < 3) {
                response = "ERR Usage: MSG <room> <text>";
            } else {
                string room = p[1];
                string entry = "[" + room + "] " + uname + ": " + p[2];
                all_rooms.insert(room);
                room_messages[room].push_back(entry);
                append_file_line(data_dir + "/history_" + room + ".txt", entry);

                // Non-blocking broadcast to all other clients in this room
                for (auto& kv : clients) {
                    if (kv.first != sock && kv.second.rooms.count(room)) {
                        enqueue_send(kv.first, "BROADCAST " + entry);
                        if (!kv.second.username.empty()) {
                            user_inbox[kv.second.username].push_back("NOTIFY " + entry);
                        }
                    }
                }
                response = "OK Message sent";
            }
        } else if (cmd == "PM") {
            auto p = split_tokens(line, 3);
            if (p.size() < 3) {
                response = "ERR Usage: PM <user> <text>";
            } else if (!users_db.count(p[1])) {
                response = "ERR Recipient not found";
            } else {
                string entry = "[PM " + uname + "->" + p[1] + "] " + p[2];
                append_file_line(data_dir + "/pm_history.txt", entry);
                user_inbox[p[1]].push_back("PM_RECV " + entry);
                user_inbox[uname].push_back("PM_SENT " + entry);
                if (online_users.count(p[1])) {
                    enqueue_send(online_users[p[1]], "PM_RECV " + entry);
                }
                response = "OK PM sent";
            }
        } else if (cmd == "HISTORY") {
            auto p = split_tokens(line, 2);
            string room = (p.size() >= 2) ? p[1] : "general";
            response = "HISTORY";
            for (const string& m : room_messages[room]) response += "\t" + m;
        } else if (cmd == "POLL") {
            response = "EVENTS";
            for (const string& ev : user_inbox[uname]) response += "\t" + ev;
            user_inbox[uname].clear();
        } else if (cmd == "FILE_START") {
            auto p = split_tokens(line, 5);
            if (p.size() < 4) {
                response = "ERR Usage: FILE_START <id> <filename> <total_chunks> [room]";
            } else {
                string fid = p[1];
                string fname = p[2];
                int total = atoi(p[3].c_str());
                string room = (p.size() >= 5) ? p[4] : "general";
                if (total <= 0) {
                    response = "ERR Invalid chunk count";
                } else {
                    if (!uploads.count(fid)) {
                        uploads[fid] = {fid, fname, total, -1, uname, room};
                        ofstream f(data_dir + "/uploads/" + fid + "_" + fname, ios::trunc);
                    }
                    response = "OK FILE_READY " + fid + " " + to_string(uploads[fid].last_chunk + 1);
                }
            }
        } else if (cmd == "FILE_STATUS") {
            auto p = split_tokens(line, 2);
            if (p.size() < 2 || !uploads.count(p[1])) {
                response = "ERR File not found";
            } else {
                response = "OK NEXT_CHUNK " + to_string(uploads[p[1]].last_chunk + 1)
                         + " " + to_string(uploads[p[1]].total_chunks);
            }
        } else if (cmd == "FILE_CHUNK") {
            auto p = split_tokens(line, 5);
            if (p.size() < 5) {
                response = "ERR Usage: FILE_CHUNK <id> <idx> <checksum> <payload>";
            } else if (!uploads.count(p[1])) {
                response = "ERR Unknown file id";
            } else {
                string fid = p[1];
                int idx = atoi(p[2].c_str());
                string expected = p[3];
                string payload = p[4];
                if (checksum_hex(payload) != expected) {
                    response = "ERR Checksum mismatch";
                } else {
                    if (idx == uploads[fid].last_chunk + 1) {
                        string path = data_dir + "/uploads/" + fid + "_" + uploads[fid].filename;
                        ofstream f(path, ios::app);
                        f << payload;
                        uploads[fid].last_chunk = idx;
                    }
                    response = "OK CHUNK_ACK " + to_string(idx) + "/" + to_string(uploads[fid].total_chunks);
                }
            }
        } else if (cmd == "FILE_LIST") {
            response = "FILES";
            for (const auto& kv : uploads) {
                const FileUpload& u = kv.second;
                response += "\t" + u.id + "|" + u.filename + "|" + u.owner + "|"
                          + to_string(u.last_chunk + 1) + "/" + to_string(u.total_chunks);
            }
        } else if (cmd == "FILE_GET") {
            auto p = split_tokens(line, 2);
            if (p.size() < 2 || !uploads.count(p[1])) {
                response = "ERR File not found";
            } else {
                string path = data_dir + "/uploads/" + p[1] + "_" + uploads[p[1]].filename;
                ifstream in(path);
                stringstream ss;
                ss << in.rdbuf();
                response = "FILE_DATA " + ss.str();
            }
        }
    }
    return response;
}

void serve_client(int client_fd) {
    #pragma omp critical(chatnest_state)
    {
        clients[client_fd] = {client_fd, "", {}, {}};
    }

    char buf[8192];
    string pending;
    while (server_running) {
        ssize_t n = recv(client_fd, buf, sizeof(buf) - 1, 0);
        if (n <= 0) break;
        buf[n] = '\0';
        pending += buf;

        size_t pos;
        while ((pos = pending.find('\n')) != string::npos) {
            string line = pending.substr(0, pos);
            pending.erase(0, pos + 1);
            if (trim_line(line) == "QUIT") {
                string bye = "OK Bye\n";
                send(client_fd, bye.c_str(), bye.size(), MSG_NOSIGNAL);
                goto disconnect;
            }
            string reply = process_command(client_fd, line);
            #pragma omp critical(chatnest_state)
            {
                enqueue_send(client_fd, reply);
            }
        }
    }

disconnect:
    #pragma omp critical(chatnest_state)
    {
        string uname = clients[client_fd].username;
        if (!uname.empty() && online_users[uname] == client_fd) {
            online_users.erase(uname);
        }
        clients.erase(client_fd);
    }
    close(client_fd);
}

int main(int argc, char* argv[]) {
    signal(SIGPIPE, SIG_IGN);
    int port = (argc >= 2) ? atoi(argv[1]) : 9090;
    int num_threads = (argc >= 3) ? atoi(argv[2]) : 4;
    if (argc >= 4) data_dir = argv[3];

    if (num_threads < 2) num_threads = 2; // 1 accept thread + at least 1 worker thread
    load_server_data();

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
    listen(server_fd, 128);

    // Lab 1 & Lab 2: Explicitly set fixed number of OpenMP threads
    omp_set_dynamic(0);
    omp_set_num_threads(num_threads);

    cout << "[Parallel ChatNest] Listening on port " << port
         << " with " << num_threads << " OpenMP threads" << endl;

    // Lab 2 & Lab 6: Parallel region with one accept thread (thread 0) and worker pool
    #pragma omp parallel shared(server_fd, client_queue, server_running)
    {
        int tid = omp_get_thread_num();
        if (tid == 0) {
            while (server_running) {
                int cfd = accept(server_fd, nullptr, nullptr);
                if (cfd < 0) continue;
                #pragma omp critical(queue_lock)
                {
                    client_queue.push(cfd);
                }
            }
        } else {
            while (server_running) {
                int cfd = -1;
                #pragma omp critical(queue_lock)
                {
                    if (!client_queue.empty()) {
                        cfd = client_queue.front();
                        client_queue.pop();
                    }
                }
                if (cfd >= 0) {
                    serve_client(cfd);
                } else {
                    usleep(5000); // wait briefly for incoming connections
                }
            }
        }
    }

    close(server_fd);
    return 0;
}
