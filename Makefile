CXX = g++
CXXFLAGS = -O2 -Wall -std=c++17
OMPFLAGS = -fopenmp

all: engine/serial_server engine/chatnest_server engine/benchmark_engine

engine/serial_server: engine/serial_server.cpp engine/chatnest_core.h
	$(CXX) $(CXXFLAGS) -o engine/serial_server engine/serial_server.cpp

engine/chatnest_server: engine/chatnest_server.cpp engine/chatnest_core.h
	$(CXX) $(CXXFLAGS) $(OMPFLAGS) -o engine/chatnest_server engine/chatnest_server.cpp

engine/benchmark_engine: engine/benchmark_engine.cpp engine/chatnest_core.h
	$(CXX) $(CXXFLAGS) $(OMPFLAGS) -o engine/benchmark_engine engine/benchmark_engine.cpp

clean:
	rm -f engine/serial_server engine/chatnest_server engine/benchmark_engine
