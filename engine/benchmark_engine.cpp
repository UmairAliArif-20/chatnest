#include <iostream>
#include <vector>
#include <string>
#include <cstdlib>
#include <iomanip>
#include <omp.h>
#include "chatnest_core.h"

using namespace std;

// Benchmarks ChatNest's core parallel workload:
// 1) Verifying checksums of N file chunks (16 KB each)
// 2) Dispatching room broadcast packets across simulated connected users
int main(int argc, char* argv[]) {
    int num_chunks = (argc >= 2) ? atoi(argv[1]) : 1000;
    int num_threads = (argc >= 3) ? atoi(argv[2]) : 1;
    int chunk_bytes = 16384; // 16 KB per file chunk

    // Prepare deterministic sample chunks
    vector<string> chunks(num_chunks);
    vector<string> expected_hashes(num_chunks);
    for (int i = 0; i < num_chunks; i++) {
        chunks[i].assign(chunk_bytes, static_cast<char>('A' + (i % 26)));
        chunks[i][0] = static_cast<char>('0' + (i % 10));
        expected_hashes[i] = checksum_hex(chunks[i]);
    }

    omp_set_dynamic(0);
    omp_set_num_threads(num_threads);

    int valid_chunks = 0;
    long long broadcast_ops = 0;
    double start_t = omp_get_wtime();

    // Lab 3 & Lab 4: #pragma omp parallel for with schedule(static) and reduction(+:...)
    #pragma omp parallel for schedule(static) reduction(+:valid_chunks, broadcast_ops)
    for (int i = 0; i < num_chunks; i++) {
        // Compute and verify chunk checksum (repeated 4 passes to model real chunk + metadata hashing)
        uint32_t h = 0;
        for (int pass = 0; pass < 4; pass++) {
            h = compute_checksum(chunks[i]);
        }
        std::ostringstream oss;
        oss << std::hex << std::setw(8) << std::setfill('0') << h;
        if (oss.str() == expected_hashes[i]) {
            valid_chunks += 1;
        }
        // Simulate formatting room broadcast envelopes for 100 online users
        for (int u = 0; u < 100; u++) {
            broadcast_ops += (h ^ static_cast<uint32_t>(u)) & 1;
        }
    }

    double end_t = omp_get_wtime();
    double elapsed_ms = (end_t - start_t) * 1000.0;

    cout << fixed << setprecision(3)
         << "chunks=" << num_chunks
         << " threads=" << num_threads
         << " valid=" << valid_chunks
         << " time_ms=" << elapsed_ms
         << " ops=" << broadcast_ops << endl;
    return 0;
}
