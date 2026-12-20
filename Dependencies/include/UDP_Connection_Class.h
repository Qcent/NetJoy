/*
Copyright (c) 2025 Dave Quinn <qcent@yahoo.com>

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.

*/
#pragma once

#ifndef UDP_CONNECTION_H
#define UDP_CONNECTION_H

#pragma comment(lib, "ws2_32.lib")

#include <iostream>
#include <cstring>
#include <string>
#include <vector>
#include <winsock2.h>
#include <ws2tcpip.h>
#include "identme.h" // query your IP address using http://ident.me

constexpr size_t DEFAULT_UDP_BUFFER_SIZE = 128;

class UDPConnection {
private:
    char hostAddress[16];
    char listenAddress[16];
    int port = 0;
    int socklen = 0;
    socklen_t addrlen = 0;
    SOCKET udpSocket = INVALID_SOCKET;
    struct sockaddr_in servaddr, cliaddr;
    struct sockaddr_in* other = nullptr; // simplifies 1 server/1 client communication
    bool silent = false;
    bool server = false;
    char* defaultBuffer = nullptr;
    size_t defaultBufferSize = 0;
    bool alloc_buff = false;

    void setSocketTimeout(int socket, int timeoutMillisec);

    // Establishes a buffer for UDP communication
    void allocate_default_buffer();

public:
    //--vv Handshaking vv--//
    enum PacketType : uint8_t {
        PACKET_SYN = 1,     // Client-> Server: request connection
        PACKET_SYN_ACK = 2, // Server-> Client: acknowledge + confirm
        PACKET_ACK = 3,     // Client-> Server: confirm handshake complete
        PACKET_ALIVE = 4,   // Client-> Server: i am still here
        PACKET_HANGUP = 5,  // ? -> ? : Goodbye!
    };
    // Simple packet structure
#pragma pack(push, 1)
    struct SIGPacket { // Keep total size below max of 24b to fit in joysender feedback buffer (joyreceiver:64b)
        uint8_t  type;         // Of PacketType
        uint16_t session_id;   // Randomly generated handshake/session ID
        uint16_t seq_number;   // Optional (for data sequencing)
        uint16_t ack_number;   // Optional (for ACK responses)
        uint8_t  payload_size; // Optional data length
        char     payload[12];  // Optional small payload
    };
#pragma pack(pop)

    // Helper to create a clean packet
    inline static SIGPacket make_packet(PacketType type, uint32_t session_id = 0) {
        SIGPacket p{};
        p.type = type;
        p.session_id = session_id;
        p.seq_number = 0;
        p.ack_number = 0;
        p.payload_size = 0;
        std::memset(p.payload, 0, sizeof(p.payload));
        return p;
    }

    const bool udp_handshake_client() {
        SIGPacket syn{ PACKET_SYN, 69420 };
        sendto(udpSocket, (const char*)&syn, sizeof(syn), 0, (sockaddr*)&servaddr, addrlen);

        timeval tv{ 1, 0 }; // 1 sec timeout
        setsockopt(udpSocket, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tv, sizeof(tv));

        sockaddr_in fromAddr{};
        int fromLen = sizeof(fromAddr);
        SIGPacket recvPkt{};
        Sleep(10);
        int recvLen = recvfrom(udpSocket, (char*)&recvPkt, sizeof(recvPkt), 0,
            (sockaddr*)&fromAddr, &fromLen);

        for (int retries = 0; retries < 3; ++retries) {
            if (recvLen < 0) {
                int err = WSAGetLastError();
                if (err == WSAETIMEDOUT || err == WSAEWOULDBLOCK) {
                    Sleep(30);
                    recvLen = recvfrom(udpSocket, (char*)&recvPkt, sizeof(recvPkt), 0,
                        (sockaddr*)&fromAddr, &fromLen);
                    continue;
                }
                else {
                    //std::cerr << "Recv error: " << err << "\n";
                    return false;
                }
            }

            if (recvPkt.type == PACKET_SYN_ACK && recvPkt.session_id == syn.session_id) {
                SIGPacket ack{ PACKET_ACK, syn.session_id };
                sendto(udpSocket, (const char*)&ack, sizeof(ack), 0,
                    (sockaddr*)&servaddr, addrlen);
                return true;
            }
        }
        //std::cerr << "Handshake failed\n";
        return false;
    }

    const bool udp_handshake_server() {
        sockaddr_in clientAddr{};
        int clientLen = sizeof(clientAddr);
        SIGPacket recvPkt{};

        Sleep(10);
        int recvLen = recvfrom(udpSocket, (char*)&recvPkt, sizeof(recvPkt), 0,
            (sockaddr*)&clientAddr, &clientLen);
        if (recvLen <= 0 || recvPkt.type != PACKET_SYN) return false;

        char addrStr[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &clientAddr.sin_addr, addrStr, INET_ADDRSTRLEN);

        SIGPacket synAck{ PACKET_SYN_ACK, recvPkt.session_id };
        sendto(udpSocket, (char*)&synAck, sizeof(synAck), 0,
            (sockaddr*)&clientAddr, clientLen);

        Sleep(10);
        // final ACK
        SIGPacket ackPkt{};
        recvLen = recvfrom(udpSocket, (char*)&ackPkt, sizeof(ackPkt), 0,
            (sockaddr*)&clientAddr, &clientLen);

        for (int retries = 0; retries < 3; ++retries) {
            if (recvLen < 0) {
                int err = WSAGetLastError();
                if (err == WSAEWOULDBLOCK || err == WSAETIMEDOUT) {
                    Sleep(30);
                    recvLen = recvfrom(udpSocket, (char*)&ackPkt, sizeof(ackPkt), 0,
                        (sockaddr*)&clientAddr, &clientLen);
                    continue;
                }
                else {
                    std::cerr << "Recv error: " << err << "\n";
                    return false;
                }
            }
            else if (recvLen > 0 && ackPkt.type == PACKET_ACK &&
                ackPkt.session_id == recvPkt.session_id) {
                //std::cerr << "Handshake success!\n";
                return true;
            }
            else {
                int err = WSAGetLastError();
                //std::cerr << "Wrong packet? Error: " << err << std::endl;
            }
        }
        //std::cerr << "Handshake incomplete.\n";
        return false;
    }

    /***********^^ HAND-SHAKING ^^****************/

public:
    UDPConnection();
    UDPConnection(const std::string& hostAddress = "127.0.0.1", int port = 5000, const std::string& listenAddress = "0.0.0.0");
    UDPConnection(int port = 5000, const std::string& listenAddress = "0.0.0.0");
    ~UDPConnection();

    // Handy Helpers
    std::string get_local_ip();
    std::vector<std::string> get_local_ips();
    std::string get_external_ip();
    void set_silence(bool setting);
    int set_server_blocking(bool block = true);
    int set_client_blocking(bool block = true);
    void set_server_timeout(int timeoutMillisec);
    void set_client_timeout(int timeoutMillisec);

    // Server-related methods...
    int start_as_server(int port);
    std::pair<SOCKET, sockaddr_in> await_connection();

    // Client-related methods...
    void start_as_client(const std::string& hostAddress, int port);
    int establish_connection(const std::string& servAddress, int PORT);   // need to provide host and port
    
    // Data communication methods..
    int send_data(const char* data, int size);
    int receive_data(char* buffer, int bufferSize);

    // new methods
    int get_available_data_size();  // dummy function, not relevant for UDP connections
    int receive_null_data(int count); // receives data over connection and does nothing with it, freeing up the socket buffer (TCP)
    bool is_server() { return server; }


    //-- Move Semantics --//
    // non-copyable
    UDPConnection(const UDPConnection&) = delete;
    UDPConnection& operator=(const UDPConnection&) = delete;

    // moveable
    UDPConnection(UDPConnection&& other) noexcept {
        *this = std::move(other);
    }

    UDPConnection& operator=(UDPConnection&& other) noexcept {
        if (this != &other) {
            // cleanup self first
            if (udpSocket != INVALID_SOCKET) {
                closesocket(udpSocket);
            }
            if (alloc_buff && defaultBuffer) {
                delete[] defaultBuffer;
            }

            // steal resources
            udpSocket = other.udpSocket;
            other.udpSocket = INVALID_SOCKET;

            defaultBuffer = other.defaultBuffer;
            defaultBufferSize = other.defaultBufferSize;
            alloc_buff = other.alloc_buff;

            hostAddress[0] = '\0';
            listenAddress[0] = '\0';
            port = other.port;
            socklen = other.socklen;
            addrlen = other.addrlen;
            servaddr = other.servaddr;
            cliaddr = other.cliaddr;
            this->other = other.other;
            silent = other.silent;
            server = other.server;

            // reset source
            other.defaultBuffer = nullptr;
            other.alloc_buff = false;
            other.other = nullptr;
        }
        return *this;
    }

};

UDPConnection::~UDPConnection() {
    if (udpSocket != INVALID_SOCKET) {
        closesocket(udpSocket);
    }
    WSACleanup();

    if (alloc_buff) {
        delete[] defaultBuffer;
        defaultBuffer = nullptr;
    }
}

UDPConnection::UDPConnection(const std::string& hostAddress, int port, const std::string& listenAddress)
    : port(port), udpSocket(INVALID_SOCKET) {
    strcpy_s(this->hostAddress, sizeof(this->hostAddress), hostAddress.c_str());
    strcpy_s(this->listenAddress, sizeof(this->listenAddress), listenAddress.c_str());

    WSADATA wsaData;
    if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0) {
        if (!silent) std::cerr << "Failed to initialize Winsock" << std::endl;
    }

    addrlen = sizeof(servaddr);
    memset(&servaddr, 0, addrlen);
    memset(&cliaddr, 0, addrlen);

    allocate_default_buffer();
}

UDPConnection::UDPConnection(int port, const std::string& listenAddress)
    : port(port), udpSocket(INVALID_SOCKET), hostAddress("") {
    strcpy_s(this->listenAddress, sizeof(this->listenAddress), listenAddress.c_str());

    WSADATA wsaData;
    if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0) {
        if (!silent) std::cerr << "Failed to initialize Winsock" << std::endl;
    }

    addrlen = sizeof(servaddr);
    memset(&servaddr, 0, addrlen);
    memset(&cliaddr, 0, addrlen);

    allocate_default_buffer();
}

UDPConnection::UDPConnection() {

    WSADATA wsaData;
    if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0) {
        if (!silent) std::cerr << "Failed to initialize Winsock" << std::endl;
    }

    addrlen = sizeof(servaddr);
    memset(&servaddr, 0, addrlen);
    memset(&cliaddr, 0, addrlen);

    allocate_default_buffer();
}


int UDPConnection::start_as_server(int PORT) {
    port = PORT;

    udpSocket = socket(AF_INET, SOCK_DGRAM, 0);
    if (udpSocket == INVALID_SOCKET) {
        if (!silent) std::cerr << "Failed to create UDP socket" << std::endl;
        return -1;
    }

    // Filling server information 
    servaddr.sin_family = AF_INET; // IPv4 
#if DEVTEST
    InetPtonA(AF_INET, "127.0.0.1", &servaddr.sin_addr);  // local only
#else
    servaddr.sin_addr.s_addr = INADDR_ANY;  // listen address
#endif

    servaddr.sin_port = htons(port);

    // Bind the socket with the server address 
    if (bind(udpSocket, (sockaddr*)&servaddr, addrlen) == SOCKET_ERROR)
    {
        if (!silent) std::cerr << "Socket Bind failed" << std::endl;
        return -1;
    }

    other = &cliaddr;
    server = true;
    return 1;
}

void UDPConnection::start_as_client(const std::string& servAddress, int PORT) {
    // Use establish_connection() for TCP cross compatibility
    strcpy_s(this->hostAddress, sizeof(this->hostAddress), servAddress.c_str());
    port = PORT;

    udpSocket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP); // <<< UDP socket
    if (udpSocket == INVALID_SOCKET) {
        if (!silent) std::cerr << "Failed to create UDP socket" << std::endl;
        exit(EXIT_FAILURE);
    }

    // Filling server information 
    servaddr.sin_family = AF_INET; // IPv4 
    // Get server ip as bit values
    inet_pton(AF_INET, hostAddress, &(servaddr.sin_addr)); // server ip
    servaddr.sin_port = htons(port);

    other = &servaddr;
}

void UDPConnection::set_silence(bool setting = true) {
    silent = setting;
}

int UDPConnection::set_server_blocking(bool block) {
    u_long mode = !block;
    return ioctlsocket(udpSocket, FIONBIO, &mode);
}
int UDPConnection::set_client_blocking(bool block) {
    u_long mode = !block;
    return ioctlsocket(udpSocket, FIONBIO, &mode);
}


int UDPConnection::send_data(const char* data, int size) {
    int bytesSent = sendto(udpSocket, data, size, 0, (sockaddr*)other, addrlen);
    if (bytesSent == SOCKET_ERROR) {
        int err = WSAGetLastError();
        if (err != WSAEWOULDBLOCK) {
            if (!silent) std::cerr << "Failed to send data :" << err << std::endl;
            return -err;
        }
        return -err;
    }
    return bytesSent;
}

int UDPConnection::receive_data(char* buffer, int bufferSize) {
    int bytesReceived = recvfrom(udpSocket, buffer, bufferSize, 0, (sockaddr*)other, &addrlen);
    if (bytesReceived == SOCKET_ERROR) {
        int err = WSAGetLastError();
        if (err != WSAEWOULDBLOCK) {
            if (!silent) std::cerr << "Failed to receive data : " << err << std::endl;
            return -err;
        }
        return -err; //lets keep errors negative
    }
    return bytesReceived;
}

void UDPConnection::allocate_default_buffer() {
    alloc_buff = true;
    defaultBuffer = new char[DEFAULT_UDP_BUFFER_SIZE];
    defaultBufferSize = DEFAULT_UDP_BUFFER_SIZE;
}

/* TCP CROSS COMPATIBILITY METHODS */
std::pair<SOCKET, sockaddr_in> UDPConnection::await_connection() {
    sockaddr_in clientAddress{};

    int bytesReceived = recvfrom(udpSocket, defaultBuffer, defaultBufferSize, 0, (sockaddr*)other, &addrlen);
    if (bytesReceived == sizeof(UDPConnection::SIGPacket)) {
        // FOR NOW SIGPackets are not associated with establishing connections
        // and should be ignored as hangup notices, to not crash out on handshaking
        // use WSASetLastError and the caller will be none the wiser **if from same thread**
        WSASetLastError(WSAEWOULDBLOCK); 
        return { INVALID_SOCKET, {} };
    }
    if (bytesReceived == SOCKET_ERROR)
    {
        int err = WSAGetLastError();
        if (err != WSAEWOULDBLOCK) if (!silent) std::cerr << "Failed to await data (SOCKET_ERROR)" << err << std::endl;
        return { INVALID_SOCKET, {} };
    }
    clientAddress = *other;
    char clientIP[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &(clientAddress.sin_addr), clientIP, INET_ADDRSTRLEN);

    if (udpSocket == INVALID_SOCKET) {
        int err = WSAGetLastError();
        if (err != WSAEWOULDBLOCK)  if (!silent) std::cerr << "Failed to accept client connection : " << err << std::endl;
        return { INVALID_SOCKET, {} };
    }

    bool connected = udp_handshake_server();
    if (!connected) {
        if (!silent) std::cerr << "Failed to perform upd handshake with " << clientIP << std::endl;
        WSASetLastError(WSAEWOULDBLOCK);
        return { INVALID_SOCKET, {} };
    }

    if (!silent)
        std::cout << "Connection from " << clientIP << ":" << ntohs(clientAddress.sin_port) << " established" << std::endl;

    return { udpSocket, clientAddress };
}

int UDPConnection::establish_connection(const std::string& servAddress, int PORT) {
    start_as_client(servAddress, PORT);
    send_data((const char*)defaultBuffer, 1);  // send 1 byte to initiate 'connection'
    /* New Handshake*/
    bool connected = udp_handshake_client();
    /**************/
    return connected;
}

int UDPConnection::get_available_data_size() {
    // For UDP, FIONREAD reports the size of the next queued datagram (0 if none).
    if (udpSocket == INVALID_SOCKET) return 0;
    u_long availableBytes = 0;
    if (ioctlsocket(udpSocket, FIONREAD, &availableBytes) != 0) return 0;
    return static_cast<int>(availableBytes);
}

int UDPConnection::receive_null_data(int count) {
    char* tempBuffer = new char[count];
    int bytesReceived = recvfrom(udpSocket, tempBuffer, count, 0, (sockaddr*)other, &addrlen);
    if (bytesReceived == SOCKET_ERROR) {
        if (!silent) std::cerr << "recvfrom failed: " << WSAGetLastError() << std::endl;
        delete[] tempBuffer;
        return -1; // Error occurred
    }
    delete[] tempBuffer;
    return bytesReceived;
}


void UDPConnection::setSocketTimeout(int socket, int timeoutMillisec) {
    // Set receive timeout
    if (setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, (const char*)&timeoutMillisec, sizeof(timeoutMillisec)) < 0) {
        if (!silent)
            if (!silent) std::cerr << "Error setting receive timeout" << std::endl;
    }

    // Set send timeout
    if (setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, (const char*)&timeoutMillisec, sizeof(timeoutMillisec)) < 0) {
        if (!silent)
            if (!silent) std::cerr << "Error setting send timeout" << std::endl;
    }
}

void UDPConnection::set_server_timeout(int timeoutMillisec) {
    setSocketTimeout(udpSocket, timeoutMillisec);
}
void UDPConnection::set_client_timeout(int timeoutMillisec) {
    setSocketTimeout(udpSocket, timeoutMillisec);
}


std::string UDPConnection::get_local_ip() {
    char hostName[256];
    if (gethostname(hostName, sizeof(hostName)) == SOCKET_ERROR) {
        if (!silent)
            if (!silent) std::cerr << "Failed to get local IP address" << std::endl;
        return "";
    }

    struct addrinfo hints {}, * result = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    if (getaddrinfo(hostName, nullptr, &hints, &result) != 0) {
        if (!silent)
            if (!silent) std::cerr << "Failed to resolve local IP address" << std::endl;
        return "";
    }

    char ipAddress[INET_ADDRSTRLEN];
    if (inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(result->ai_addr)->sin_addr, ipAddress, sizeof(ipAddress)) == nullptr) {
        if (!silent)
            if (!silent) std::cerr << "Failed to convert local IP address to string" << std::endl;
        return "";
    }

    freeaddrinfo(result);

    return ipAddress;
}

std::vector<std::string> UDPConnection::get_local_ips() {
    std::vector<std::string> addresses;

    char hostName[256];

    if (gethostname(hostName, sizeof(hostName)) == SOCKET_ERROR) {
        if (!silent)
            std::cerr << "Failed to get hostname" << std::endl;
        return addresses;
    }

    struct addrinfo hints {}, * result = nullptr;

    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    if (getaddrinfo(hostName, nullptr, &hints, &result) != 0) {
        if (!silent)
            std::cerr << "Failed to resolve local IP addresses" << std::endl;
        return addresses;
    }

    for (auto* ptr = result; ptr != nullptr; ptr = ptr->ai_next) {
        auto* addr = reinterpret_cast<sockaddr_in*>(ptr->ai_addr);

        char ipAddress[INET_ADDRSTRLEN];

        if (inet_ntop(AF_INET, &addr->sin_addr,
            ipAddress, sizeof(ipAddress)) != nullptr) {

            std::string ip(ipAddress);

            // Avoid duplicates
            if (std::find(addresses.begin(), addresses.end(), ip)
                == addresses.end()) {
                addresses.push_back(ip);
            }
        }
    }

    freeaddrinfo(result);

    return addresses;
}


std::string UDPConnection::get_external_ip() {
    char addr[16];
    identme(addr, sizeof(addr));
    return addr;
}

#endif // UDP_CONNECTION_H