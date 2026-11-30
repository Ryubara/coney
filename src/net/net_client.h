// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/error.h"
#include "core/pad.h"
#include "net/event_channel.h"
#include "net/link_quality.h"
#include "net/protocol.h"
#include "net/snapshot.h"
#include "net/transport.h"

namespace coney::net {

/// How a NetClient runs. Durations are counted in the game's fixed steps, never in real time.
struct ClientConfig {
    std::string playerName = "Player";       ///< sent in Hello; the server refuses one that is not validPlayerName()
    std::uint32_t pingIntervalSteps = 6;     ///< a Ping to the server this often (5 a second at 30 Hz)
    std::uint32_t timeoutSteps = 300;        ///< the server heard from for this long is taken for gone (10 s at 30 Hz)
    std::uint32_t connectTimeoutSteps = 150; ///< giving up on a connection or handshake after this long (5 s at 30 Hz)
    /// The steps each InputCommands carries, the newest and those before it: 1 to kMaxInputCommands. 4 rides out
    /// three lost packets in a row for 3 extra bytes or so while the pad is unchanged (Coney's choice).
    std::uint32_t inputSteps = 4;
    /// How much faster or slower than its own speed the client's game runs while the server says its commands come
    /// late or wait too long (clockSpeedPercent()). 2 gains or loses a step in 50, slowly enough not to be seen.
    /// Coney's choice.
    std::uint32_t clockNudgePercent = 2;
};

/// Where a client's session is.
enum class ClientState : std::uint8_t {
    Idle,        ///< never connected
    Connecting,  ///< waiting for the transport's connection
    Handshaking, ///< connected, Hello sent, waiting for Welcome or Reject
    Connected,   ///< joined: Welcome received
    Disconnected ///< ended; end() says why
};

/// Why a client's session ended.
enum class ClientEnd : std::uint8_t {
    None,           ///< not ended
    Left,           ///< disconnect() was called
    Unreachable,    ///< the transport could not connect (nobody there, or a connection refused)
    TimedOut,       ///< no connection, Welcome or traffic in time
    Rejected,       ///< the server sent Reject; rejectReason() says why
    ServerClosed,   ///< the server sent Bye (it stopped, or dropped this client); byeReason() says why
    ConnectionLost, ///< the connection went with no Bye
    ProtocolError,  ///< the server sent something that does not decode or comes out of turn
};

/// A movie the host's game started (its MovieStart event): what a client's MovieDone names it by.
/// @coney-only network play; the original has none
struct HostMovie {
    std::uint32_t step = 0; ///< the server's step its MovieStart came in
    std::string name;       ///< the movie's name
};

/// A client's session layer: connects, says Hello, waits for Welcome or Reject, keeps the connection alive with
/// Pings and notices when the server goes quiet, all counted in fixed steps. It knows nothing of the game; later
/// layers send input commands and receive snapshots over the same connection.
/// Coney's own; the original has no network play (docs/guides/multiplayer.md#sessions).
///
/// Call order as NetServer's: receive() before each step, send() after it, advance() once a frame.
class NetClient {
  public:
    /// A client on `transport`, which must outlive it.
    NetClient(Transport& transport, ClientConfig config);
    NetClient(const NetClient&) = delete;
    NetClient& operator=(const NetClient&) = delete;
    /// Leaves (disconnect()) if connected.
    ~NetClient();

    /// Starts connecting to the server at `address`:`port`. Fails as Transport::connect() does, or with
    /// InvalidArgument when a session is under way (Connecting, Handshaking or Connected) or ClientConfig::inputSteps
    /// is out of range.
    [[nodiscard]] std::expected<void, Error> connect(std::string_view address, std::uint16_t port);
    /// Says Bye and closes the connection; the session ends as Left. Nothing happens when no session is under way.
    void disconnect();

    /// Passes the frame's elapsed time to the transport and to the round-trip clock.
    void advance(std::uint64_t elapsedNs);
    /// One step's receiving: every waiting transport event and message (drain()), then the step's timeouts.
    void receive();
    /// Every waiting transport event and message, with no step counted toward a time-out: for a wait between steps
    /// (NetPlay::takeHostStep()), which is not a step.
    void drain();
    /// One step's sending: once joined, the input commands of this step and the few before it (InputCommands), a
    /// SnapshotAck when receive() decoded a newer snapshot, and a Ping when due; then a flush.
    void send();
    /// The pad the next send() sends: this game's player 1 pad, which plays the host's pad port 2.
    void setPad(const PadSample& pad) { m_pad = pad; }

    /// Where the session is.
    [[nodiscard]] ClientState state() const { return m_state; }
    /// Why the session ended; ClientEnd::None while it has not.
    [[nodiscard]] ClientEnd end() const { return m_end; }
    /// The server's reason, for ClientEnd::Rejected.
    [[nodiscard]] std::optional<RejectReason> rejectReason() const { return m_rejectReason; }
    /// The server's reason, for ClientEnd::ServerClosed.
    [[nodiscard]] std::optional<ByeReason> byeReason() const { return m_byeReason; }
    /// What Welcome said, once Connected (and after, until the next connect()).
    [[nodiscard]] std::uint8_t playerSlot() const { return m_welcome.playerSlot; }
    /// The server's fixed simulation steps a second, from Welcome.
    [[nodiscard]] std::uint16_t stepRateHz() const { return m_welcome.stepRateHz; }
    /// The server's name, from Welcome.
    [[nodiscard]] const std::string& serverName() const { return m_welcome.serverName; }
    /// What the server last said of this client's input commands (InputTiming), once Connected; nothing before the
    /// first.
    [[nodiscard]] const std::optional<InputTiming>& inputTiming() const { return m_timing; }
    /// The speed the client's game clock should run at, percent: 100, or 100 plus ClientConfig::clockNudgePercent
    /// while the server's last InputTiming has its lead below the target (the commands come late: step faster, so
    /// they are sent sooner), or minus it while the lead is over the target by more than one (they wait longer than
    /// they need to). Always 100 when not Connected.
    [[nodiscard]] std::uint32_t clockSpeedPercent() const;
    /// The snapshots decoded from the server this session: the newest's humans, and the history the next ones are
    /// decoded against. Empty until the first.
    [[nodiscard]] const SnapshotReceiver& snapshots() const { return m_snapshots; }
    /// The server's game events this session, held until takeEvents() reaches their step.
    [[nodiscard]] const EventReceiver& events() const { return m_events; }
    /// The server's game events whose step is at most `step` (the server's step the client now shows), each once, in
    /// order (EventReceiver::take()).
    [[nodiscard]] std::vector<ArrivedEvent> takeEvents(std::uint32_t step) { return m_events.take(step); }
    /// Drops the server's events held, unhanded (EventReceiver::discardHeld()): those of a level that has ended.
    void discardEvents() { m_events.discardHeld(); }
    /// The newest level order (LoadLevel) not yet taken, once: the level this client's game should load. A newer order
    /// that comes before this one is taken replaces it. Nothing when there is none.
    [[nodiscard]] std::optional<LoadLevel> takeLevelOrder() { return std::exchange(m_levelOrder, std::nullopt); }
    /// The level being loaded: the newest order until levelLoaded() answers it; nothing when this client is in the
    /// host's level (or none was ordered). Snapshots and one-shot events that arrive meanwhile are dropped.
    [[nodiscard]] const std::optional<LoadLevel>& loadingLevel() const { return m_loading; }
    /// This client's game has loaded the level of order `load`: tells the server at once (LevelLoaded). Nothing happens
    /// for any load but the one being loaded.
    void levelLoaded(std::uint32_t load);
    /// The ends of the host's missions since the last call, oldest first.
    [[nodiscard]] std::vector<MissionEnd> takeMissionEnds() { return std::exchange(m_missionEnds, {}); }
    /// The host's newest movie this session: the server's step its MovieStart event came in and the movie's name, which
    /// this client's own copy names in its movieDone(). Nothing before the first.
    [[nodiscard]] const std::optional<HostMovie>& hostMovie() const { return m_hostMovie; }
    /// This client's copy of the host's movie of `movieStep` (the host's step its MovieStart came in) has ended, or its
    /// player skipped it: tells the server at once (MovieDone). Nothing happens when not Connected.
    void movieDone(std::uint32_t movieStep, bool skipped);
    /// This client's own copy of the host's movie of `movieStep` (the host's step its MovieStart came in) has begun:
    /// tells the server at once (MovieBegan), so the host waits for its end past the movie time-out. Nothing happens
    /// when not Connected.
    void movieBegan(std::uint32_t movieStep);
    /// The round trip and loss to the server.
    [[nodiscard]] const LinkQuality& quality() const { return m_quality; }
    /// One line for the Network page and the log: the state, and for an ended session why.
    [[nodiscard]] std::string describe() const;
    /// How it runs, as made.
    [[nodiscard]] const ClientConfig& config() const { return m_config; }

  private:
    // Handles one decoded message from the server.
    void handle(const Message& message);
    // Ends the session as `end`, closing the connection (after a Bye when `bye`).
    void finish(ClientEnd end, bool bye, ByeReason reason = ByeReason::Quit);
    // Sends a message to the server; a failure means the connection is gone, which the transport will report.
    void sendToServer(const Message& message);

    Transport& m_transport;
    ClientConfig m_config;
    ClientState m_state = ClientState::Idle;
    ClientEnd m_end = ClientEnd::None;
    std::optional<RejectReason> m_rejectReason;
    std::optional<ByeReason> m_byeReason;
    PeerId m_peer = 0;
    Welcome m_welcome;
    LinkQuality m_quality;
    std::uint64_t m_nowNs = 0;
    std::uint32_t m_stepsInState = 0; // steps since the state last changed, for the connect timeout
    std::uint32_t m_stepsSinceHeard = 0;
    std::uint64_t m_steps = 0;           // steps since joining, for the ping schedule and the pad's step
    PadSample m_pad;                     // sent by send(); unplugged until setPad()
    std::optional<InputTiming> m_timing; // the server's latest, while Connected
    // The pads of the latest steps sent, by step % kMaxInputCommands, for the next InputCommands to repeat.
    std::array<PadSample, kMaxInputCommands> m_sent{};
    SnapshotReceiver m_snapshots;
    EventReceiver m_events;
    std::uint32_t m_ackDue = 0; // the newest snapshot decoded since the last send(), to acknowledge; 0 for none
    std::optional<LoadLevel> m_levelOrder; // takeLevelOrder()
    std::optional<LoadLevel> m_loading;    // loadingLevel()
    std::vector<MissionEnd> m_missionEnds; // takeMissionEnds()
    std::optional<HostMovie> m_hostMovie;  // hostMovie()
};

} // namespace coney::net
