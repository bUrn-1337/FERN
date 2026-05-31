CXX      := g++
CXXFLAGS := -std=c++17 -Wall -Wextra -Wpedantic -pthread -O2

# Source roots
SRC := src

# ─── Server ──────────────────────────────────────────────────────────────────
SERVER_SRCS := \
    $(SRC)/main_server.cpp        \
    $(SRC)/server/server.cpp      \
    $(SRC)/server/session.cpp     \
    $(SRC)/server/filestore.cpp

SERVER_BIN := fern_server

# ─── Client ──────────────────────────────────────────────────────────────────
CLIENT_SRCS := \
    $(SRC)/main_client.cpp        \
    $(SRC)/client/client.cpp

CLIENT_BIN := fern_client

# ─── Targets ─────────────────────────────────────────────────────────────────

.PHONY: all server client clean

all: server client

server: $(SERVER_SRCS) $(SRC)/server/server.h $(SRC)/server/session.h \
        $(SRC)/server/filestore.h $(SRC)/common/protocol.h $(SRC)/common/message.h
	$(CXX) $(CXXFLAGS) -I$(SRC) $(SERVER_SRCS) -o $(SERVER_BIN)
	@echo "Built: $(SERVER_BIN)"

client: $(CLIENT_SRCS) $(SRC)/client/client.h \
        $(SRC)/common/protocol.h $(SRC)/common/message.h
	$(CXX) $(CXXFLAGS) -I$(SRC) $(CLIENT_SRCS) -o $(CLIENT_BIN)
	@echo "Built: $(CLIENT_BIN)"

clean:
	rm -f $(SERVER_BIN) $(CLIENT_BIN)
	@echo "Cleaned."
