// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <chrono>
#include <httplib.h>
#include "shadnet/proxy.h"

namespace ShadNet::Proxy {

/// A plain HTTP connection, direct or, while the player has set one, through the proxy.
class HttpClient final : public httplib::ClientImpl {
public:
    using httplib::ClientImpl::ClientImpl;

private:
    bool create_and_connect_socket(Socket& socket, httplib::Error& error) override {
        if (!On()) {
            return httplib::ClientImpl::create_and_connect_socket(socket, error);
        }
        // The connection's time-out covers the way through the proxy.
        const auto timeout = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::seconds{connection_timeout_sec_} +
            std::chrono::microseconds{connection_timeout_usec_});
        socket.sock = Connect(host_, static_cast<u16>(port_), timeout);
        if (socket.sock == NoSocket) {
            error = httplib::Error::ProxyConnection;
            return false;
        }
        return true;
    }
};

} // namespace ShadNet::Proxy
