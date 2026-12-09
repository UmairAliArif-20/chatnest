# ChatNest: Campus Chat and File-Sharing Application

**Course:** Parallel and Distributed Computing (BS Software Engineering, 2026)  
**Department:** Department of Software Engineering, NUML Islamabad  
**Group 11:** Umair Ali Arif, Iqtedar Mehdi, Rafiah Abbasi  
**Project:** #19 ChatNest (Labs 1-3 and Lab 14 concepts)

## Overview
ChatNest is a multi-user campus chat and file-sharing application. The parallel engine is written in C++ using OpenMP directives from the PDC Lab Manual (`#pragma omp parallel`, `#pragma omp for`, `#pragma omp critical`, `omp_set_num_threads`, `omp_get_thread_num`, `omp_get_wtime`) and POSIX TCP sockets. The web client uses Python's built-in HTTP server with zero external packages.

## Requirements (Linux Mint / Ubuntu)
- `g++` with OpenMP support (`sudo apt install g++ make`)
- `python3` (pre-installed on Linux Mint / Ubuntu)

## Build and Run
```bash
make
./run_chatnest.sh 4
```
Then open `http://127.0.0.1:8080` in your browser.

To run the Phase 2 single-threaded serial prototype:
```bash
./engine/serial_server 9091 data_serial
```

To run the Phase 5 automated test suite:
```bash
python3 tests/run_tests.py
```

To run the Phase 6 performance benchmarks (1, 2, 4, 8 threads across 3 input sizes):
```bash
python3 benchmarks/run_benchmarks.py
```

## User Manual
1. **Sign Up and Log In:** Enter a username and password on the home screen, click **Sign Up**, then click **Log In**.
2. **Join Rooms:** Select `#general`, `#campus-news`, or `#study-group` from the left sidebar, or type a new room name and click **Join**.
3. **Send Room Messages:** Type a message in the center chat bar and click **Send**. All room history is saved on the server under `data/`.
4. **Private Messages:** Click an online user on the left sidebar (or enter their username) and click **Send PM**.
5. **Chunked File Sharing and Resume:** Pick a file on the right panel and click **Upload**. Each chunk is checked using a 32-bit FNV-1a checksum. If the connection drops (or you click **Drop**), click **Resume** to continue from the last verified chunk.
