#include "orca_http.h"
#include <arpa/inet.h>
#include <asm-generic/errno-base.h>
#include <asm-generic/socket.h>
#include <bits/signal_types.h>
#include <netinet/in.h>
#include <signal.h>
#include <time.h>
#include <errno.h>
#include <linux/in.h>
#include <linux/in6.h>
#include <linux/tcp.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/endian.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

typedef struct Server {
	int fd;
	uint32_t port;
} Server;

static volatile sig_atomic_t ctrl_c = 0;

static void closeServerCtrlC(int sig) {
	(void)sig;
	ctrl_c = 1;
}

static bool findHeaderEnd(const uint8_t *buffer, size_t length, size_t *headerLength) {
        if(buffer == NULL || headerLength == NULL) return false;

        for(size_t i = 0; i + 3 < length; i++) {
                if(buffer[i] == '\r' && buffer[i+1] == '\n' && buffer[i+2] == '\r' && buffer[i+3] == '\n') {
                        *headerLength = i + 4;
                        return true;
                }
        }

        return false;
}

static bool receiveAllBytesFromRequestHeader(int fd, uint8_t *buffer, size_t capacity, size_t *receivedData) {
	if(fd < 0 || buffer == NULL || capacity == 0 || receivedData == NULL) return false;

	size_t n = 0;
	size_t headerLength = 0;

	while(n < capacity) {
		ssize_t received = recv(fd, buffer + n, capacity - n, 0);
		if(received < 0) {
			if(errno == EINTR) {
				if(ctrl_c) return false;
				continue;
			}
			return false;
		}
		if(received == 0) return false;

		n += (size_t)received;

		if(findHeaderEnd(buffer, n, &headerLength)) {
			*receivedData = n;
			return true;
		}
	}

	*receivedData = n;
	return false;
}

static bool receiveAllBytesFromRequestBody(int fd, uint8_t *buffer, size_t length) {
	if(fd < 0 || (buffer == NULL && length > 0)) return false;

	size_t n = 0;

	while(n < length) {
		ssize_t received = recv(fd, buffer + n, length - n, 0);
		if(received < 0) {
			if(errno == EINTR) {
				if(ctrl_c) return false;
				continue;
			}
			return false;
		}
		if(received == 0) return false;

		n += (size_t)received;
	}

	return true;
}

static bool sendAllBytesForResponse(int fd, const uint8_t *buffer, size_t length) {
	if(buffer == NULL) return false;
	if(length == 0) return true;

	size_t n = 0;
	do {
		ssize_t sent = send(fd, buffer + n, length - n, MSG_NOSIGNAL);
		if(sent < 0) {
			if(errno == EINTR) {
				if(ctrl_c) return false;
				continue;
			}
			return false;
		}
		if(sent == 0) return false;

		n += (size_t)sent;

	} while(n < length);

	return true;
}

void orcaServerLog(const char *msg, OrcaServerLogType type) {
	if(msg == NULL) return;

	time_t now = time(NULL);
	struct tm *local = localtime(&now);
	if(local == NULL) return;

	switch(type) {
		case ORCA_SERVER_LOG_ERROR:
			fprintf(stderr, "[ERROR] - %02d-%02d-%02d | %02d:%02d:%02d | %s\n",
					local->tm_year + 1900, local->tm_mon, local->tm_mday,
					local->tm_hour, local->tm_min, local->tm_sec, msg);
			break;
		case ORCA_SERVER_LOG_MESSAGE:
			fprintf(stdout, "[LOG] - %02d-%02d-%02d | %02d:%02d:%02d | %s\n",
					local->tm_year + 1900, local->tm_mon, local->tm_mday,
					local->tm_hour, local->tm_min, local->tm_sec, msg);
			break;
	}
}

bool orcaListenAndServe(OrcaApp *app, uint32_t port) {
	if(app == NULL) return false;

	Server server;
	server.fd = socket(AF_INET6, SOCK_STREAM, 0);
	server.port = port;

	if(server.fd < 0) return false;

	int opt = 1;
	if(setsockopt(server.fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) < 0) {
		close(server.fd);
		server.fd = -1;
		return false;
	}

	struct sockaddr_in6 addr = {0};
	const char *ip = getenv("ORCA_DEFAULT_SERVER_IP");
	if(ip == NULL) {
		addr.sin6_addr = in6addr_any;

	} else if(inet_pton(AF_INET6, ip, &addr.sin6_addr) != 1) {
		close(server.fd);
		server.fd = -1;
		orcaServerLog("Failed to set default server IP", ORCA_SERVER_LOG_ERROR);
		return false;
	}
	addr.sin6_family = AF_INET6;
	addr.sin6_port = htons(port);

	int ipv6Only = 0;
	if(setsockopt(server.fd, IPPROTO_IPV6, IPV6_V6ONLY, &ipv6Only, sizeof(ipv6Only)) < 0) {
		close(server.fd);
		server.fd = -1;
		return false;
	}

	if(bind(server.fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
		close(server.fd);
		server.fd = -1;
		orcaServerLog("Failed to bind socket", ORCA_SERVER_LOG_ERROR);
		return false;
	}

	if(listen(server.fd, 10) < 0) {
		close(server.fd);
		server.fd = -1;
		orcaServerLog("Failed to listen", ORCA_SERVER_LOG_ERROR);
		return false;
	}

	char initialLog[17];
	snprintf(initialLog, sizeof(initialLog), "Serving on :%u", server.port);
	orcaServerLog(initialLog, ORCA_SERVER_LOG_MESSAGE);

	ctrl_c = 0;
	struct sigaction sa = {0};
	sa.sa_handler = closeServerCtrlC;
	sigemptyset(&sa.sa_mask);
	sa.sa_flags = 0;

	if(sigaction(SIGINT, &sa, NULL) < 0) {
		close(server.fd);
		server.fd = -1;
		return false;
	}

	while(app->is_running && !ctrl_c) {
		struct sockaddr_in6 clientAddr = {0};
		socklen_t clientAddrLenght = sizeof(clientAddr);

		int clientFd = accept(server.fd, (struct sockaddr*)&clientAddr, &clientAddrLenght);
		if(clientFd < 0) {
			if(errno == EINTR) {
				if(ctrl_c) break;
				continue;
			}
			break;
		}

		int flag = 1;
		if(setsockopt(clientFd, IPPROTO_TCP, TCP_NODELAY, (char*)&flag, sizeof(int)) < 0) {
			close(clientFd);
			clientFd = -1;
			continue;
		}

		orcaServerLog("Client connected", ORCA_SERVER_LOG_MESSAGE);

		uint8_t receivedBuffer[8192];
		size_t receivedData = 0;

		if(!receiveAllBytesFromRequestHeader(clientFd, receivedBuffer, sizeof(receivedBuffer), &receivedData)) {
			close(clientFd);
			clientFd = -1;
			orcaServerLog("Failed to receive all bytes from request header", ORCA_SERVER_LOG_ERROR);
			continue;
		}

		size_t headerLength = 0;
		if(!findHeaderEnd(receivedBuffer, receivedData, &headerLength)) {
			close(clientFd);
			clientFd = -1;
			orcaServerLog("Failed to find header end", ORCA_SERVER_LOG_ERROR);
			continue;
		}

		size_t contentLength = 0;
		if(!orcaRequestGetContentLength((const char*)receivedBuffer, headerLength, &contentLength)) {
			close(clientFd);
			clientFd = -1;
			orcaServerLog("Failed to get content length", ORCA_SERVER_LOG_ERROR);
			continue;
		}

		if(contentLength > sizeof(receivedBuffer) - headerLength) {
			close(clientFd);
			clientFd = -1;
			orcaServerLog("Request body exceeds buffer capacity", ORCA_SERVER_LOG_ERROR);
			continue;
		}

		size_t bodyReceived = receivedData - headerLength;
		if(bodyReceived > contentLength) {
			close(clientFd);
			clientFd = -1;
			orcaServerLog("Unexpected extra request data", ORCA_SERVER_LOG_ERROR);
			continue;
		}

		size_t bodyRemaining = contentLength - bodyReceived;
		if(bodyRemaining > 0) {
			if(!receiveAllBytesFromRequestBody(clientFd, receivedBuffer + receivedData, bodyRemaining)) {
				close(clientFd);
				clientFd = -1;
				orcaServerLog("Failed to receive all bytes from request body", ORCA_SERVER_LOG_ERROR);
				continue;
			}

			receivedData += bodyRemaining;
		}

		OrcaRequest request = {0};
		OrcaResponse response = {0};

		if(!orcaRequestParse((char*)receivedBuffer, receivedData, &request)) {
			close(clientFd);
			clientFd = -1;
			orcaServerLog("Failed to parse request", ORCA_SERVER_LOG_ERROR);
			continue;
		}

		OrcaHandler handler = orcaRouterResolver(&app->router, &request);
		if(handler == NULL) {
			response.status = 404;
			response.contentType = "application/json";
			response.body = "{\"error\":\"Not found\"}";
			response.bodyLength = strlen(response.body);

		} else handler(&request, &response);

		uint8_t *sendBuffer = NULL;
		size_t sendBufferLength = 0;

		if(!orcaResponseSerialize(&response, (char**)&sendBuffer, &sendBufferLength)) {
			response = (OrcaResponse) {
				.status = 500,
				.contentType = "application/json",
				.body = "{\"error\":\"Internal server error\"}",
				.bodyLength = strlen("{\"error\":\"Internal server error\"}")
			};

			if(!orcaResponseSerialize(&response, (char**)&sendBuffer, &sendBufferLength)) {
				close(clientFd);
				clientFd = -1;
				orcaRequestFree(&request);
				orcaServerLog("Failed to serialize the response", ORCA_SERVER_LOG_ERROR);
				continue;
			}
		}

		if(sendBuffer != NULL) {
			if(!sendAllBytesForResponse(clientFd, sendBuffer, sendBufferLength)) {
				free(sendBuffer);
				close(clientFd);
				clientFd = -1;
				orcaRequestFree(&request);
				orcaServerLog("Failed to send all bytes for response", ORCA_SERVER_LOG_ERROR);
				continue;
			}
			free(sendBuffer);
		}

		orcaRequestFree(&request);
		close(clientFd);
		clientFd = -1;
	}

	close(server.fd);
	server.fd = -1;
	return true;
}
