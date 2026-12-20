#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <omp.h>
#include <string>
#include <vector>

#include "chatnest_core.h"

using namespace std;

// Benchmarks ChatNest's parallel work using OpenMP:
// 1) Verifying checksums of N file chunks (16 KB each)
// 2) Simulating broadcast packet formatting for 100 users per chunk
int main(int argc, char* argv[]) {
    int num_chunks = 1000;
    int num_threads = 1;
    if (argc >= 2) num_chunks = atoi(argv[1]);
    if (argc >= 3) num_threads = atoi(argv[2]);

    int chunk_bytes = 16384; // 16 KB per file chunk

    // Create sample file chunks and their expected checksums
    vector<string> chunks(num_chunks);
    vector<string> expected_hashes(num_chunks);

    for (int i = 0; i < num_chunks; i++) {
        char letter = 'A' + (i % 26);
        chunks[i] = string(chunk_bytes, letter);
        chunks[i][0] = '0' + (i % 10);
        expected_hashes[i] = checksum_hex(chunks[i]);
    }

    omp_set_num_threads(num_threads);

    int valid_chunks = 0;
    long long broadcast_ops = 0;
    double start_time = omp_get_wtime();

    // Split the loop across OpenMP threads and combine the totals safely
    #pragma omp parallel for schedule(static) reduction(+:valid_chunks, broadcast_ops)
    for (int i = 0; i < num_chunks; i++) {
        unsigned int hash = 0;
        for (int pass = 0; pass < 4; pass++) {
            hash = compute_checksum(chunks[i]);
        }

        if (to_hex(hash) == expected_hashes[i]) {
            valid_chunks = valid_chunks + 1;
        }

        // Simulate formatting room broadcast packets for 100 online users
        for (int user = 0; user < 100; user++) {
            broadcast_ops = broadcast_ops + ((hash ^ (unsigned int)user) & 1);
        }
    }

    double end_time = omp_get_wtime();
    double elapsed_ms = (end_time - start_time) * 1000.0;

    cout << fixed << setprecision(3)
         << "chunks=" << num_chunks
         << " threads=" << num_threads
         << " valid=" << valid_chunks
         << " time_ms=" << elapsed_ms
         << " ops=" << broadcast_ops << endl;

    return 0;
}
