CXX = g++
CXXFLAGS = -std=c++17 -Wall -Wextra -pedantic

SERVER_MODULES = Qt6Network Qt6Sql libargon2
CLIENT_MODULES = Qt6Widgets Qt6Network Qt6Multimedia Qt6MultimediaWidgets

SERVER_SOURCES = server.cpp Channel.cpp ChatArchive.cpp Authentication.cpp User.cpp PasswordHasher.cpp ModerationManager.cpp
CLIENT_SOURCES = client.cpp MediaPreview.cpp

.PHONY: all clean run-server run-client

all: chat_server chat_client

chat_server: $(SERVER_SOURCES) Channel.h ChatArchive.h Authentication.h User.h PasswordHasher.h MediaProtocol.h ModerationManager.h
	$(CXX) $(CXXFLAGS) $(shell pkg-config --cflags $(SERVER_MODULES)) $(SERVER_SOURCES) $(shell pkg-config --libs $(SERVER_MODULES)) -o $@

chat_client: $(CLIENT_SOURCES) MediaPreview.h MediaProtocol.h
	$(CXX) $(CXXFLAGS) $(shell pkg-config --cflags $(CLIENT_MODULES)) $(CLIENT_SOURCES) $(shell pkg-config --libs $(CLIENT_MODULES)) -o $@

run-server: chat_server
	./chat_server

run-client: chat_client
	./chat_client

clean:
	rm -f chat_server chat_client authentication_test
