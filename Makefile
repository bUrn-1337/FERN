CXX      := g++
CXXFLAGS := -std=c++17 -Wall -Wextra -Wpedantic -pthread -O2
LIBS     := -lssl -lcrypto -lz

SRC := src

# ─── Shared crypto source (used by both server and client binaries) ───────────
CRYPTO_SRC := $(SRC)/common/crypto.cpp

# ─── Server ──────────────────────────────────────────────────────────────────
SERVER_SRCS := \
    $(SRC)/main_server.cpp        \
    $(SRC)/server/server.cpp      \
    $(SRC)/server/session.cpp     \
    $(SRC)/server/filestore.cpp   \
    $(SRC)/server/lru_cache.cpp   \
    $(CRYPTO_SRC)

SERVER_BIN := fern_server

# ─── Client ──────────────────────────────────────────────────────────────────
CLIENT_SRCS := \
    $(SRC)/main_client.cpp        \
    $(SRC)/client/client.cpp      \
    $(CRYPTO_SRC)

CLIENT_BIN := fern_client

# ─── Stress test ─────────────────────────────────────────────────────────────
STRESS_SRCS := \
    tests/concurrent_test.cpp     \
    $(SRC)/server/server.cpp      \
    $(SRC)/server/session.cpp     \
    $(SRC)/server/filestore.cpp   \
    $(SRC)/server/lru_cache.cpp   \
    $(SRC)/client/client.cpp      \
    $(CRYPTO_SRC)

STRESS_BIN := fern_stress_test

# ─── Targets ─────────────────────────────────────────────────────────────────

.PHONY: all server client stress test clean

all: server client

server: $(SERVER_SRCS)
	$(CXX) $(CXXFLAGS) -I$(SRC) $(SERVER_SRCS) -o $(SERVER_BIN) $(LIBS)
	@echo "Built: $(SERVER_BIN)"

client: $(CLIENT_SRCS)
	$(CXX) $(CXXFLAGS) -I$(SRC) $(CLIENT_SRCS) -o $(CLIENT_BIN) $(LIBS)
	@echo "Built: $(CLIENT_BIN)"

stress: $(STRESS_SRCS)
	$(CXX) $(CXXFLAGS) -I$(SRC) $(STRESS_SRCS) -o $(STRESS_BIN) $(LIBS)
	@echo "Built: $(STRESS_BIN)"

test: stress
	./$(STRESS_BIN)

clean:
	rm -f $(SERVER_BIN) $(CLIENT_BIN) $(STRESS_BIN)
	@echo "Cleaned."
