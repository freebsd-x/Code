// A command run in the project's folder, by the desktop's Terminal service: started, stopped,
// and what it prints. One at a time. The desktop starts it only in the folder the user gave
// Code, and ends it with Code's window. (An empty command: the person's own shell.)
#pragma once

#include <shared/protocol.h>
#include <xkit/xbus_client.h>

#include <algorithm>
#include <cstring>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace code {

class Runner {
public:
    std::function<void(uint32_t)> started;            // its session, before anything it printed
    std::function<void(std::string_view)> printed;   // as it comes
    std::function<void()> ended;                      // after the last of it
    std::function<void()> refused;                    // it wasn't started

    [[nodiscard]] bool running() const { return starting_ || session_ != 0; }

    void start(fbx::xkit::XBusClient& bus, const std::string& command, uint16_t cols = 240, uint16_t rows = 50) {
        namespace sh = fbx::shared;
        if (running()) return;
        starting_ = true, stop_ = false;
        sh::TerminalCreateRequest req{};
        std::strncpy(req.name_, "Code", sizeof(req.name_) - 1);
        std::strncpy(req.command_, command.c_str(), sizeof(req.command_) - 1);
        req.cols_ = cols, req.rows_ = rows;          // (wide: programs that fit their lines to it cut none)
        bus.Call("com.freebsdx.Terminal", static_cast<uint32_t>(sh::TerminalOpcode::CreateSession), bytes(req),
                 [this, &bus](const sh::XBusMessage& m) {
                     sh::TerminalSessionReady r{};
                     std::memcpy(&r, m.payload_, sizeof(r));
                     starting_ = false;
                     if (r.success_ == 0) {
                         early_.clear(), early_ends_.clear();
                         if (refused) refused();
                         return;
                     }
                     session_ = r.id_;
                     if (started) started(session_);
                     // What it printed, and that it ended, may have come before this answer did.
                     const auto early = std::move(early_);
                     early_.clear();
                     for (const auto& [id, text] : early) if (id == session_ && printed) printed(text);
                     const bool gone = std::find(early_ends_.begin(), early_ends_.end(), session_) != early_ends_.end();
                     early_ends_.clear();
                     if (gone) return over();
                     if (stop_) stop(bus);
                 });
    }
    void stop(fbx::xkit::XBusClient& bus) {
        namespace sh = fbx::shared;
        if (starting_) { stop_ = true; return; }
        if (session_ == 0) return;
        sh::TerminalSessionIdRequest req{};
        req.session_id_ = session_;
        bus.Call("com.freebsdx.Terminal", static_cast<uint32_t>(sh::TerminalOpcode::DestroySession), bytes(req), nullptr);
        over();
    }
    // Every message the desktop sends to all; those about it are taken.
    void heard(const fbx::shared::XBusMessage& m) {
        namespace sh = fbx::shared;
        if (std::strcmp(m.service_name_, "com.freebsdx.Terminal") != 0) return;
        if (m.opcode_ == static_cast<uint32_t>(sh::TerminalOpcode::OutputChunk)) {
            sh::TerminalDataChunk c{};
            std::memcpy(&c, m.payload_, sizeof(c));
            if (c.size_ > sizeof(c.data_)) return;
            const std::string_view text(reinterpret_cast<const char*>(c.data_), c.size_);
            if (starting_) early_.emplace_back(c.session_id_, std::string(text));
            else if (c.session_id_ == session_ && printed) printed(text);
        } else if (m.opcode_ == static_cast<uint32_t>(sh::TerminalOpcode::SessionChanged)) {
            sh::TerminalSessionIdRequest r{};
            std::memcpy(&r, m.payload_, sizeof(r));
            if (r.session_id_ == 0) return;
            if (starting_) early_ends_.push_back(r.session_id_);   // (another one's, maybe)
            else if (r.session_id_ == session_) over();
        }
    }

private:
    template <class T>
    static std::span<const uint8_t> bytes(const T& t) { return {reinterpret_cast<const uint8_t*>(&t), sizeof(t)}; }
    void over() {
        session_ = 0;
        if (ended) ended();
    }
    uint32_t session_ = 0;
    std::vector<uint32_t> early_ends_;
    bool starting_ = false, stop_ = false;
    std::vector<std::pair<uint32_t, std::string>> early_;
};

}  // namespace code
