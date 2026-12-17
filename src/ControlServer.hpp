// Control port for external tools (the RSR200 control panel, scripts): a small
// TCP server that lets them read and change the receiver's settings while a
// program streams from it. rsr200_tcp and the SoapySDR driver host the same
// class, so a tool works with both. Protocol: docs/control-protocol.md.
//
// On the same port: raw text lines (telnet, scripts), and HTTP for browsers:
// GET / serves the panel page, GET /ws is a WebSocket with the same lines.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "Receiver.hpp"

#include <atomic>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace rsr200 {

constexpr int CONTROL_PROTOCOL_VERSION = 1;
constexpr int CONTROL_DEFAULT_PORT = 55590;

class ControlServer {
public:
    struct Host {
        std::string name;                   // greeting host=..., e.g. "rsr200_tcp", "onair"
        std::function<Args()> state;        // every key with its current value, "control" included
        // Applies one key; returns "" on success, else the reason it was refused.
        std::function<std::string(const std::string &key, const std::string &value)> set;
    };

    ControlServer(Host host, LogFunction log);
    ~ControlServer();
    ControlServer(const ControlServer &) = delete;
    ControlServer &operator=(const ControlServer &) = delete;

    // Listens on address:port (port 0 = any free one). False and `error` if that fails.
    bool start(const std::string &address, int port, std::string &error);
    void stop();
    int port() const { return _port; }

    // Folder with the panel's web files (index.html ...); empty = the built-in page.
    void setWebRoot(const std::string &dir);

    // Sends changed state now instead of at the next poll (4 per second).
    void changed();

    // Sends "log <text>" to every client, as the host's console shows it.
    // The last 200 lines also go to each new client after the state.
    void log(const std::string &text);

private:
    struct Client;

    void acceptLoop();
    void pushLoop();
    void serve(std::shared_ptr<Client> c);
    void serveHttp(std::shared_ptr<Client> c, const std::string &request);
    void handleLine(Client &c, const std::string &line);
    void sendLine(Client &c, const std::string &line);
    void broadcast(const std::vector<std::string> &lines);
    std::string greeting() const;
    Args currentState();

    Host _host;
    LogFunction _log;
    std::string _webRoot;
    std::mutex _webMutex;

    std::atomic<bool> _run{false};
    std::atomic<int> _port{0};
    intptr_t _listener = -1;
    std::thread _acceptThread, _pushThread;

    std::mutex _clientsMutex;
    std::vector<std::shared_ptr<Client>> _clients;
    std::atomic<int> _activeClients{0};

    std::mutex _stateMutex; // guards _last and serialises calls to the host
    Args _last;
    std::atomic<bool> _changed{false};

    std::mutex _logMutex;
    std::deque<std::string> _logHistory;
};

// Keys the control port offers for a Receiver: settings, sensors, link.
Args receiverControlState(Receiver &rx);
// Writes one of the writable keys to the Receiver; "" or the error.
std::string receiverControlSet(Receiver &rx, const std::string &key, const std::string &value);
// Writable keys (antenna, input1, ...), as receiverControlSet takes them.
const std::vector<std::string> &receiverControlKeys();

// For tests and the WebSocket handshake.
std::string sha1(const std::string &data);       // 20 raw bytes
std::string base64(const std::string &data);

} // namespace rsr200
