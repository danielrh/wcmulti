#include <stdint.h>
#include <stdio.h>
#include <math.h>
#include <chrono>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <netdb.h>
#include <algorithm>
#include <deque>
#include <map>
#include <vector>
#include <google/protobuf/descriptor.h>
#include <google/protobuf/io/coded_stream.h>
#include <google/protobuf/message.h>
#include <google/protobuf/wire_format_lite.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <poll.h>
#include "wcnet_transport.h"
#include "wcnet_perf.h"
#include "wcnet_log.h"
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

namespace wc {

MessageCategory category_of(const NetworkMessage &msg) {
    return msg.has_chat() || msg.has_in_flight_scene() || msg.has_restart_choice() || msg.has_presence() || msg.has_tie_presence() || msg.has_priv_presence()
           ? CAT_CHAT : CAT_GAME;
}

const char *message_type_name(const NetworkMessage &msg) {
    if (msg.has_connect()) return "connect";
    if (msg.has_game()) return "game";
    if (msg.has_frame()) return "frame";
    if (msg.has_chat()) return "chat";
    if (msg.has_start_mission_req()) return "start_mission_req";
    if (msg.has_start_briefing_req()) return "start_briefing_req";
    if (msg.has_briefing_start()) return "briefing_start";
    if (msg.has_restart_choice()) return "restart_choice";
    if (msg.has_in_flight_scene()) return "in_flight_scene";
    if (msg.has_presence()) return "presence";
    if (msg.has_tie_hello()) return "tie_hello";
    if (msg.has_tie_frame()) return "tie_frame";
    if (msg.has_tie_presence()) return "tie_presence";
    if (msg.has_tie_owners()) return "tie_owners";
    if (msg.has_priv_hello()) return "priv_hello";
    if (msg.has_priv_presence()) return "priv_presence";
    if (msg.has_priv_state()) return "priv_state";
    if (msg.has_priv_owners()) return "priv_owners";
    if (msg.has_priv_scene()) return "priv_scene";
    if (msg.has_priv_hit()) return "priv_hit";
    if (msg.has_priv_shot()) return "priv_shot";
    if (msg.has_priv_missile()) return "priv_missile";
    if (msg.has_priv_reflect()) return "priv_reflect";
    if (msg.has_priv_pod_taken()) return "priv_pod_taken";
    if (msg.has_ipx_hello()) return "ipx_hello";
    if (msg.has_ipx_packet()) return "ipx_packet";
    if (msg.has_doom_hello()) return "doom_hello";
    if (msg.has_doom_start()) return "doom_start";
    if (msg.has_doom_packet()) return "doom_packet";
    if (msg.has_doom_gone()) return "doom_gone";
    if (msg.has_wolf_hello()) return "wolf_hello";
    if (msg.has_wolf_room()) return "wolf_room";
    if (msg.has_wolf_state()) return "wolf_state";
    if (msg.has_wolf_event()) return "wolf_event";
    if (msg.has_wolf_snap()) return "wolf_snap";
    return "none";
}

// ---------------------------------------------------------------------------
// Connection: protobuf (de)serialization and per-category queues

// What a message may take in memory once parsed, and what the messages parked unread on a link may take together: the
// game's own are a few kilobytes.
enum { kParsedMost = 64 << 20, kNestingMost = 8, kBlockCost = 16 };

// A parsed message of that type on its own, with the pointer to it and what malloc keeps beside it.
static size_t object_cost(const google::protobuf::Descriptor *type) {
    static std::map<const google::protobuf::Descriptor *, size_t> known;
    std::map<const google::protobuf::Descriptor *, size_t>::iterator it = known.find(type);
    if (it != known.end()) {
        return it->second;
    }
    const google::protobuf::Message *proto = google::protobuf::MessageFactory::generated_factory()->GetPrototype(type);
    size_t cost = (proto ? proto->SpaceUsedLong() : 1024) + sizeof(void *) + kBlockCost;
    known[type] = cost;
    return cost;
}

// What parsing a message would take in memory, worked out from its bytes before any of it is parsed: an entry of a
// repeated message is two bytes on the wire and a whole object here, so a megabyte could ask for hundreds.  false when
// the bytes do not parse.
static bool wire_cost(google::protobuf::io::CodedInputStream &in, const google::protobuf::Descriptor *type, int depth,
                      size_t *cost) {
    using google::protobuf::FieldDescriptor;
    using google::protobuf::internal::WireFormatLite;
    if (depth > kNestingMost) {
        return false;
    }
    for (;;) {
        const uint32_t tag = in.ReadTag();
        if (tag == 0) {
            return in.ConsumedEntireMessage();
        }
        const FieldDescriptor *field = type->FindFieldByNumber(WireFormatLite::GetTagFieldNumber(tag));
        uint64_t value64;
        uint32_t value32;
        switch (WireFormatLite::GetTagWireType(tag)) {
        case WireFormatLite::WIRETYPE_VARINT:
            if (!in.ReadVarint64(&value64)) {
                return false;
            }
            *cost += field ? 8 : 32;   // (an unknown field is kept, in a list of its own)
            break;
        case WireFormatLite::WIRETYPE_FIXED32:
            if (!in.ReadLittleEndian32(&value32)) {
                return false;
            }
            *cost += field ? 8 : 32;
            break;
        case WireFormatLite::WIRETYPE_FIXED64:
            if (!in.ReadLittleEndian64(&value64)) {
                return false;
            }
            *cost += field ? 8 : 32;
            break;
        case WireFormatLite::WIRETYPE_LENGTH_DELIMITED: {
            if (!in.ReadVarint32(&value32) || value32 > (uint32_t)kParsedMost) {
                return false;
            }
            if (field && field->type() == FieldDescriptor::TYPE_MESSAGE) {
                *cost += object_cost(field->message_type());
                google::protobuf::io::CodedInputStream::Limit limit = in.PushLimit((int)value32);
                const bool ok = wire_cost(in, field->message_type(), depth + 1, cost);
                in.PopLimit(limit);
                if (!ok) {
                    return false;
                }
            } else {
                // A string, bytes, a packed array (an entry is a byte at least, and 8 at most here) or an unknown field.
                *cost += (size_t)value32 * (field && field->is_packable() ? 8 : 1) + sizeof(std::string) + kBlockCost;
                if (!in.Skip((int)value32)) {
                    return false;
                }
            }
            break;
        }
        default:
            return false;   // (groups: wc.proto has none)
        }
        if (*cost > (size_t)kParsedMost) {
            return false;
        }
    }
}

// A message off the wire, weighed and then parsed: false (and the link is the caller's to close) when it does not
// parse or would take more memory than kParsedMost.
static bool parse_weighed(const std::string &data, NetworkMessage &msg, const char *what) {
    google::protobuf::io::CodedInputStream in((const uint8_t *)data.data(), (int)data.size());
    size_t cost = object_cost(NetworkMessage::descriptor());
    if (data.size() > (size_t)kParsedMost || !wire_cost(in, NetworkMessage::descriptor(), 0, &cost)) {
        wclog(0, "%s: a message that does not parse, or would take more than %d MiB parsed", what, (int)(kParsedMost >> 20));
        return false;
    }
    if (!msg.ParseFromArray(data.data(), (int)data.size())) {
        wclog(0, "%s: protobuf parse failed", what);
        return false;
    }
    return true;
}

Connection::Connection() : stream_(NULL) {}
Connection::~Connection() { close(); }

// The password of the games made and joined from here (WCPASSWORD: the page's Private box, a launcher, the command
// line), read as each link is taken up; 64 characters of it at most.
static std::string link_password() {
    const char *env = getenv("WCPASSWORD");
    std::string password = env ? env : "";
    if (password.size() > 64) {
        password.resize(64);
    }
    return password;
}

static bool g_passwordRefused = false;
bool link_password_refused() { return g_passwordRefused; }

void Connection::adopt(Stream *stream) {
    close();
    stream_ = stream;
    password_ = link_password();
    authSent_ = false;
    authSeen_ = password_.empty();
    heardAt_ = perf_now_ms();
}

void Connection::take_over(Connection &from) {
    close();
    stream_ = from.stream_;
    password_ = from.password_;
    authSent_ = from.authSent_;
    authSeen_ = from.authSeen_;
    held_.swap(from.held_);
    heldBestEffort_.swap(from.heldBestEffort_);
    heldAfter_ = from.heldAfter_;
    heldFailed_ = from.heldFailed_;
    heardAt_ = from.heardAt_;
    for (int i = 0; i < NUM_CATEGORIES; i++) {
        queues_[i].swap(from.queues_[i]);
        parkedBytes_[i] = from.parkedBytes_[i];
        from.parkedBytes_[i] = 0;
    }
    from.stream_ = NULL;
}

// Our password goes first on a link, once (wc.proto: Auth).
bool Connection::send_auth() {
    if (authSent_ || password_.empty() || !stream_) {
        return true;
    }
    authSent_ = true;
    NetworkMessage auth;
    auth.mutable_auth()->set_password(password_);
    std::string out;
    return auth.SerializeToString(&out) && stream_->send(out);
}

// The other side's first message, when we have a password: its own, the same.  false: the link is not for us.
bool Connection::take_auth(const NetworkMessage &msg) {
    if (msg.has_auth() && msg.auth().refused()) {
        wclog(0, "wrong password: %s has another than ours%s", describe().c_str(), password_.empty() ? " (we gave none)" : "");
        g_passwordRefused = true;
        return false;
    }
    const bool ok = msg.has_auth() ? !password_.empty() && msg.auth().password() == password_ : authSeen_;
    if (!ok && stream_) {
        // (told why, so that its player is: the link closes after this)
        NetworkMessage refusal;
        refusal.mutable_auth()->set_refused(true);
        std::string out;
        if (refusal.SerializeToString(&out)) {
            stream_->send(out);
        }
    }
    if (msg.has_auth()) {
        if (password_.empty()) {
            // (the other side has one and we have none: it will not take our messages)
            wclog(0, "wrong password: %s has one and we have none", describe().c_str());
            g_passwordRefused = true;
            return false;
        }
        if (msg.auth().password() != password_) {
            wclog(0, "wrong password from %s: closed", describe().c_str());
            g_passwordRefused = true;
            return false;
        }
        authSeen_ = true;
        g_passwordRefused = false;
        return true;
    }
    if (!authSeen_) {
        wclog(0, "no password from %s, and ours is set: closed", describe().c_str());
        g_passwordRefused = true;
        return false;
    }
    return true;
}

void Connection::close() {
    for (int i = 0; i < NUM_CATEGORIES; i++) {
        queues_[i].clear();
        parkedBytes_[i] = 0;
    }
    held_.clear();
    heldBestEffort_.clear();
    heldAfter_ = 0;
    heldFailed_ = false;
    if (stream_) {
        stream_->close();
        delete stream_;
        stream_ = NULL;
    }
}

bool Connection::send(const NetworkMessage &msg) {
    if (!stream_ || !send_auth()) {
        return false;
    }
    if (wclog_level() >= 3) {
        wclog(3, "SEND %s", msg.DebugString().c_str());
    }
    std::string out;
    if (!msg.SerializeToString(&out)) {
        wclog(0, "protobuf serialize failed");
        return false;
    }
    if (out.empty()) {
        wclog(0, "refusing to send an empty message");
        return false;
    }
    return stream_->send(out);
}

// Test aids: a slow or a bad connection, made on one machine (from the
// environment, so the page's ?env.NAME=value sets them too).  Each applies
// to what comes in, so with the same figures on both machines the round trip
// is twice the delay.
//   WCNET_LAG=<ms>      one-way delay: every message is held back that long
//   WCNET_JITTER=<ms>   on top of that, a random delay of up to that much,
//                       different for every message.  The link is ordered:
//                       a message cannot overtake the one before it, so a
//                       late one holds the next ones back too
//   WCNET_DROP=<pct>[:<ms>]  that share of the messages is lost in transit.
//                       The link is reliable: a lost message is sent again,
//                       and it and everything behind it arrive <ms> later
//                       (default: a round trip plus 150 ms, what the fast
//                       retransmit of SCTP or TCP costs once the other side
//                       has noticed the gap from the three messages that
//                       follow it at twenty a second)
//   WCNET_BURST=<periodMs>:<lossMs>[:<spikeMs>]  every period, the messages
//                       of <lossMs> are lost and those of the <spikeMs> after
//                       them are held up that long, a queue draining: what a
//                       satellite handover does (Starlink's, every 15 s).  By
//                       the wall clock, so that both machines have it at the
//                       same moments, as a dish does to both directions
//   WCNET_SEED=<n>      the random sequence (fixed by default: a run repeats)
struct Impairment {
    bool on;
    double lag, jitter, drop, recover;
    double burstPeriod, burstLoss, burstSpike;
    uint32_t state;  // xorshift
    Impairment() : on(false), lag(0), jitter(0), drop(0), recover(0), burstPeriod(0), burstLoss(0), burstSpike(0), state(0x9e3779b9u) {
        const char *env = getenv("WCNET_LAG");
        lag = env && env[0] ? atof(env) : 0;
        env = getenv("WCNET_JITTER");
        jitter = env && env[0] ? atof(env) : 0;
        env = getenv("WCNET_DROP");
        drop = env && env[0] ? atof(env) / 100.0 : 0;
        const char *colon = env ? strchr(env, ':') : NULL;
        recover = colon ? atof(colon + 1) : 2 * lag + 150;
        env = getenv("WCNET_BURST");
        if (env && env[0]) {
            burstPeriod = atof(env);
            const char *p = strchr(env, ':');
            burstLoss = p ? atof(p + 1) : 0;
            p = p ? strchr(p + 1, ':') : NULL;
            burstSpike = p ? atof(p + 1) : 0;
        }
        env = getenv("WCNET_SEED");
        if (env && env[0]) {
            state ^= (uint32_t)strtoul(env, NULL, 10) * 2654435761u;
        }
        if (lag < 0) lag = 0;
        if (jitter < 0) jitter = 0;
        if (drop < 0) drop = 0;
        if (drop > 1) drop = 1;
        if (burstPeriod <= 0 || burstLoss + burstSpike <= 0) burstPeriod = 0;
        on = lag > 0 || jitter > 0 || drop > 0 || burstPeriod > 0;
        if (on) {
            wclog(1, "simulated link: %.0f ms delay, %.0f ms jitter, %.1f%% of the messages lost (%.0f ms to recover one)%s",
                  lag, jitter, 100 * drop, recover, burstPeriod > 0 ? ", and bursts" : "");
            if (burstPeriod > 0) {
                wclog(1, "simulated link: every %.0f ms a burst: %.0f ms of loss, then %.0f ms of queue", burstPeriod, burstLoss, burstSpike);
            }
        }
    }
    // Where in the burst's period the wall clock is.
    double burst_phase() {
        if (burstPeriod <= 0) {
            return -1;
        }
        using namespace std::chrono;
        double wall = duration<double, std::milli>(system_clock::now().time_since_epoch()).count();
        return fmod(wall, burstPeriod);
    }
    double random() {  // 0 <= r < 1
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return (state >> 8) / 16777216.0;
    }
    // When a best-effort message that came in now is let through: -1 when it
    // is lost (nothing sends it again), else now plus the delay and the
    // jitter, in no particular order.
    double due_best_effort(double now) {
        double phase = burst_phase();
        if ((drop > 0 && random() < drop) || (phase >= 0 && phase < burstLoss)) {
            return -1;
        }
        return now + lag + jitter * random() + (phase >= burstLoss && phase < burstLoss + burstSpike ? burstSpike : 0);
    }
    // When a message that came in now is let through.  (A burst of lost
    // messages costs one recovery plus their spacing: each is sent again
    // on its own account, and the first holds the others back.)
    double due(double now, double *after) {
        double at = now + lag + jitter * random();
        double phase = burst_phase();
        if (phase >= burstLoss && phase < burstLoss + burstSpike) {
            at += burstSpike;
        }
        if ((drop > 0 && random() < drop) || (phase >= 0 && phase < burstLoss)) {
            at += recover;
        }
        if (at < *after) {
            at = *after;  // behind the one before it
        }
        *after = at;
        return at;
    }
};

static Impairment &impairment() {
    static Impairment imp;
    return imp;
}

static void pause_ms(double ms) {
#ifdef __EMSCRIPTEN__
    emscripten_sleep((unsigned)(ms < 1 ? 1 : ms));
#else
    usleep((useconds_t)(ms * 1000.0));
#endif
}

RecvStatus Connection::read_raw(std::string &data, bool blocking) {
    Impairment &imp = impairment();
    if (!imp.on) {
        return stream_->recv(data, blocking);
    }
    // Take in everything that has arrived, each with its time to be let
    // through, then hand out what is due.
    while (!heldFailed_) {
        std::string in;
        RecvStatus st = stream_->recv(in, false);
        if (st.ok()) {
            held_.push_back(std::make_pair(imp.due(perf_now_ms(), &heldAfter_), in));
        } else {
            heldFailed_ = st.failed();
            break;
        }
    }
    if (held_.empty()) {
        if (heldFailed_) {
            return RecvStatus::STATUS_FAIL;
        }
        if (!blocking) {
            return RecvStatus::STATUS_NO_DATA;
        }
        std::string in;
        RecvStatus st = stream_->recv(in, true);
        if (!st.ok()) {
            return st;
        }
        held_.push_back(std::make_pair(imp.due(perf_now_ms(), &heldAfter_), in));
    }
    double wait = held_.front().first - perf_now_ms();
    if (wait > 0) {
        if (!blocking) {
            return RecvStatus::STATUS_NO_DATA;
        }
        pause_ms(wait);
    }
    data = held_.front().second;
    held_.pop_front();
    return RecvStatus::STATUS_OK;
}

RecvStatus Connection::read_raw_best_effort(std::string &data) {
    Impairment &imp = impairment();
    if (!imp.on) {
        return stream_->recv_best_effort(data);
    }
    for (;;) {
        std::string in;
        RecvStatus st = stream_->recv_best_effort(in);
        if (!st.ok()) {
            if (st.failed() && heldBestEffort_.empty()) {
                return st;
            }
            break;
        }
        double at = imp.due_best_effort(perf_now_ms());
        if (at < 0) {
            continue;  // lost
        }
        // In order of their times: a later one may overtake an earlier one.
        std::deque<std::pair<double, std::string> >::iterator it = heldBestEffort_.end();
        while (it != heldBestEffort_.begin() && (it - 1)->first > at) {
            --it;
        }
        heldBestEffort_.insert(it, std::make_pair(at, in));
    }
    if (heldBestEffort_.empty() || heldBestEffort_.front().first > perf_now_ms()) {
        return RecvStatus::STATUS_NO_DATA;
    }
    data = heldBestEffort_.front().second;
    heldBestEffort_.pop_front();
    return RecvStatus::STATUS_OK;
}

bool Connection::send_best_effort(const NetworkMessage &msg) {
    if (!stream_ || !send_auth()) {
        return false;
    }
    std::string out;
    if (!msg.SerializeToString(&out) || out.empty()) {
        return false;
    }
    return stream_->send_best_effort(out);
}

RecvStatus Connection::poll_best_effort(NetworkMessage &msg) {
    if (!stream_) {
        return RecvStatus::STATUS_FAIL;
    }
    std::string data;
    RecvStatus st = read_raw_best_effort(data);
    if (!st.ok()) {
        return st;
    }
    if (!parse_weighed(data, msg, "best effort")) {
        close();
        return RecvStatus::STATUS_FAIL;
    }
    // (nothing is taken from a link before its password, and that comes the reliable way)
    if (!authSeen_ || msg.has_auth()) {
        return RecvStatus::STATUS_NO_DATA;
    }
    heardAt_ = perf_now_ms();
    return RecvStatus::STATUS_OK;
}

RecvStatus Connection::read_one(NetworkMessage &msg, bool blocking) {
    if (!stream_) {
        return RecvStatus::STATUS_FAIL;
    }
    for (;;) {
        std::string data;
        RecvStatus st = read_raw(data, blocking);
        if (!st.ok()) {
            return st;
        }
        if (!parse_weighed(data, msg, describe().c_str())) {
            close();
            return RecvStatus::STATUS_FAIL;
        }
        if (!take_auth(msg)) {
            close();
            return RecvStatus::STATUS_FAIL;
        }
        if (msg.has_auth()) {
            continue;   // (the password itself is no message of the game's)
        }
        heardAt_ = perf_now_ms();
        if (wclog_level() >= 3) {
            wclog(3, "RECV %s", msg.DebugString().c_str());
        }
        return RecvStatus::STATUS_OK;
    }
}

// A message of the kind nobody asked for waits for whoever takes that kind.  A session that takes none of it (a game
// with no chat of its own; a guest not yet let in) would keep every one a peer sends, so the wait has an end: the chat
// kind (chat, presence) loses its oldest, which nobody misses; the game's cannot lose one, and the link goes.
bool Connection::park(MessageCategory cat, const NetworkMessage &msg) {
    enum { kParkedMost = 65536, kParkedBytes = kParsedMost };
    const size_t size = (size_t)msg.SpaceUsedLong();
    while (!queues_[cat].empty() && (queues_[cat].size() >= kParkedMost || parkedBytes_[cat] + size > kParkedBytes)) {
        if (cat != CAT_CHAT) {
            wclog(0, "%s: more of the game's messages than are kept, with nobody taking them: closing", describe().c_str());
            close();
            return false;
        }
        parkedBytes_[cat] -= std::min(parkedBytes_[cat], (size_t)queues_[cat].front().SpaceUsedLong());
        queues_[cat].pop_front();
    }
    parkedBytes_[cat] += size;
    queues_[cat].push_back(msg);
    return true;
}

// The next parked message of that kind, if any.
bool Connection::unpark(MessageCategory cat, NetworkMessage &msg) {
    if (queues_[cat].empty()) {
        return false;
    }
    msg = queues_[cat].front();
    queues_[cat].pop_front();
    const size_t size = (size_t)msg.SpaceUsedLong();
    parkedBytes_[cat] -= size < parkedBytes_[cat] ? size : parkedBytes_[cat];
    return true;
}

RecvStatus Connection::recv(MessageCategory cat, NetworkMessage &msg) {
    if (unpark(cat, msg)) {
        return RecvStatus::STATUS_OK;
    }
    // Blocking: the time this takes is what a frame waits for the others.
    double began = perf_now_ms();
    while (true) {
        RecvStatus st = read_one(msg, true);
        if (!st.ok()) {
            return st;
        }
        MessageCategory got = category_of(msg);
        if (got == cat) {
            perf_wait(perf_now_ms() - began);
            return RecvStatus::STATUS_OK;
        }
        if (!park(got, msg)) {
            return RecvStatus::STATUS_FAIL;
        }
    }
}

RecvStatus Connection::poll(MessageCategory cat, NetworkMessage &msg) {
    if (unpark(cat, msg)) {
        return RecvStatus::STATUS_OK;
    }
    // Everything that has arrived is read, until one of `cat` turns up: a
    // chat line in front of a frame must not hide the frame.
    while (true) {
        RecvStatus st = read_one(msg, false);
        if (!st.ok()) {
            return st;
        }
        MessageCategory got = category_of(msg);
        if (got == cat) {
            return RecvStatus::STATUS_OK;
        }
        if (!park(got, msg)) {
            return RecvStatus::STATUS_FAIL;
        }
    }
}

const NetworkMessage *Connection::peek(MessageCategory cat) const {
    if (queues_[cat].empty()) {
        return NULL;
    }
    return &queues_[cat].front();
}

// ---------------------------------------------------------------------------
// TCP: 3-byte big-endian length prefix per message; its top bit marks a
// best-effort message, which TCP carries reliably all the same (a test
// link's drops are the simulated ones, wcnet_transport.cpp above).

template <class Fn>
static ssize_t xfer_all(const Fn &fn, unsigned char *buf, size_t size) {
    size_t done = 0;
    while (size) {
        ssize_t cur = fn(buf, size);
        if (cur < 0) {
            if (errno == EINTR) {
                continue;
            }
            return cur;
        }
        if (cur == 0) {
            return (ssize_t)done;
        }
        done += cur;
        buf += cur;
        size -= cur;
    }
    return (ssize_t)done;
}

struct SendFn {
    int fd;
    ssize_t operator()(unsigned char *b, size_t n) const { return ::send(fd, b, n, 0); }
};
struct RecvFn {
    int fd;
    ssize_t operator()(unsigned char *b, size_t n) const { return ::recv(fd, b, n, 0); }
};

static std::string peer_name(int fd) {
    sockaddr_storage addr;
    socklen_t len = sizeof(addr);
    char host[NI_MAXHOST], port[NI_MAXSERV];
    if (getpeername(fd, (sockaddr *)&addr, &len) == 0 &&
        getnameinfo((sockaddr *)&addr, len, host, sizeof(host), port, sizeof(port),
                    NI_NUMERICHOST | NI_NUMERICSERV) == 0) {
        return std::string("tcp ") + host + ":" + port;
    }
    char buf[32];
    snprintf(buf, sizeof(buf), "tcp fd %d", fd);
    return buf;
}

class TcpStream;
// The connections a listener has taken that are still open here: anyone who reaches the port makes one, so there are
// only so many (far more than any game's seats, or an IPX network's machines), and one that has sent nothing at all
// kSilentMs after it came (every game's guest says who it is at once) is closed.
static std::vector<TcpStream *> g_accepted;
enum { kAcceptedMost = 64, kSilentMs = 30000 };

class TcpStream : public Stream {
public:
    explicit TcpStream(int fd, bool accepted = false) : fd_(fd), name_(peer_name(fd)), acceptedAt_(perf_now_ms()) {
        if (accepted) {
            g_accepted.push_back(this);
        }
    }
    ~TcpStream() {
        close();
        for (size_t i = 0; i < g_accepted.size(); i++) {
            if (g_accepted[i] == this) {
                g_accepted.erase(g_accepted.begin() + i);
                break;
            }
        }
    }

    // How many accepted connections are open, the silent ones past their time closed first.
    static int accepted_open() {
        const double now = perf_now_ms();
        int open = 0;
        for (size_t i = 0; i < g_accepted.size(); i++) {
            TcpStream *s = g_accepted[i];
            // (no whole message yet and nothing waiting to be read: a guest whose hello this side has not got round to is not silent)
            if (s->fd_ != -1 && !s->heard_ && now - s->acceptedAt_ > kSilentMs && !s->readable()) {
                wclog(1, "%s said nothing in %d s: closed", s->name_.c_str(), kSilentMs / 1000);
                s->close();
            }
            open += s->fd_ != -1;
        }
        return open;
    }

    virtual bool is_open() const { return fd_ != -1; }

    virtual void close() {
        if (fd_ != -1) {
            ::close(fd_);
            fd_ = -1;
        }
    }

    virtual bool send(const std::string &bytes) { return send_marked(bytes, false); }
    virtual bool send_best_effort(const std::string &bytes) { return send_marked(bytes, true); }

    virtual RecvStatus recv(std::string &bytes, bool blocking) {
        if (take(reliable_, bytes)) {
            return RecvStatus::STATUS_OK;
        }
        for (;;) {
            bool bestEffort;
            RecvStatus st = read_frame(bytes, blocking, &bestEffort);
            if (!st.ok() || !bestEffort) {
                return st;
            }
            if (!keep(bestEffort_, bytes)) {
                return RecvStatus::STATUS_FAIL;
            }
        }
    }

    virtual RecvStatus recv_best_effort(std::string &bytes) {
        while (bestEffort_.empty()) {
            bool bestEffort;
            RecvStatus st = read_frame(bytes, false, &bestEffort);
            if (!st.ok()) {
                return st;
            }
            if (bestEffort) {
                return RecvStatus::STATUS_OK;
            }
            if (!keep(reliable_, bytes)) {
                return RecvStatus::STATUS_FAIL;
            }
        }
        take(bestEffort_, bytes);
        return RecvStatus::STATUS_OK;
    }

    virtual std::string describe() const { return name_; }

private:
    bool send_marked(const std::string &bytes, bool bestEffort) {
        if (fd_ == -1) {
            return false;
        }
        size_t len = bytes.length();
        if (len == 0 || len >= (1u << 23)) {
            wclog(0, "message size %d out of range for tcp framing", (int)len);
            return false;
        }
        std::string out;
        out.reserve(len + 3);
        out.push_back((char)((len >> 16) | (bestEffort ? 0x80 : 0)));
        out.push_back((char)(len >> 8));
        out.push_back((char)len);
        out += bytes;
        SendFn fn = { fd_ };
        if (xfer_all(fn, (unsigned char *)&out[0], out.length()) < (ssize_t)out.length()) {
            perror("wcnet send failed");
            return false;
        }
        return true;
    }

    // One message off the socket, of either kind.  What has arrived is read into rx_ and a message leaves it when all of
    // it is there: a peer that sends a length and stops holds nothing up when the caller would not wait (it held the
    // whole emulator in the read of the rest).  rx_ holds one message of the framing's largest and one read, no more.
    RecvStatus read_frame(std::string &bytes, bool blocking, bool *bestEffort) {
        enum { kHeader = 3, kRead = 65536 };
        for (;;) {
            if (fd_ == -1) {
                return RecvStatus::STATUS_FAIL;
            }
            if (rx_.size() >= kHeader) {
                const unsigned char *h = (const unsigned char *)rx_.data();
                const size_t len = ((size_t)(h[0] & 0x7f) << 16) | ((size_t)h[1] << 8) | h[2];
                if (len == 0) {
                    wclog(0, "empty message received");
                    return RecvStatus::STATUS_FAIL;
                }
                if (rx_.size() >= kHeader + len) {
                    heard_ = true;
                    *bestEffort = (h[0] & 0x80) != 0;
                    bytes.assign(rx_, kHeader, len);
                    rx_.erase(0, kHeader + len);
                    return RecvStatus::STATUS_OK;
                }
            }
            if (!blocking && !readable()) {
                return fd_ == -1 ? RecvStatus::STATUS_FAIL : RecvStatus::STATUS_NO_DATA;
            }
            unsigned char in[kRead];
            ssize_t got;
            do {
                got = ::recv(fd_, in, sizeof(in), 0);
            } while (got < 0 && errno == EINTR);
            if (got <= 0) {
                if (got < 0) {
                    perror("wcnet recv failed");
                } else {
                    wclog(1, rx_.empty() ? "connection closed by peer" : "connection closed by peer mid-message");
                }
                return RecvStatus::STATUS_FAIL;
            }
            rx_.append((const char *)in, (size_t)got);
        }
    }

    // (poll, not select: a descriptor past FD_SETSIZE, which a host with many connections reaches, is not one an
    // fd_set holds)
    bool readable() const {
        struct pollfd p = { fd_, POLLIN, 0 };
        return ::poll(&p, 1, 0) > 0;
    }

    // What is read while looking for the other kind is kept, up to a point, so that a peer that sends only what nobody
    // takes fills no more memory than this.  Best-effort messages may be lost, and the oldest are; the others may not,
    // and the link goes.
    bool keep(std::deque<std::string> &queue, const std::string &bytes) {
        enum { kKeptMost = 65536, kKeptBytes = 64 << 20, kKeptBestEffort = 4096 };
        const bool lossy = &queue == &bestEffort_;
        while (!queue.empty() && (queue.size() >= (size_t)(lossy ? kKeptBestEffort : kKeptMost) || keptBytes_ + bytes.size() > kKeptBytes)) {
            if (!lossy) {
                wclog(0, "%s: more unread messages than are kept: closing", name_.c_str());
                close();
                return false;
            }
            keptBytes_ -= queue.front().size();
            queue.pop_front();
        }
        keptBytes_ += bytes.size();
        queue.push_back(bytes);
        return true;
    }

    bool take(std::deque<std::string> &queue, std::string &bytes) {
        if (queue.empty()) {
            return false;
        }
        bytes = queue.front();
        queue.pop_front();
        keptBytes_ -= bytes.size();
        return true;
    }

    int fd_;
    std::string name_;
    std::string rx_;   // bytes off the socket that are not a whole message yet
    double acceptedAt_;
    bool heard_ = false;   // a whole message has come
    std::deque<std::string> reliable_, bestEffort_;  // read while looking for the other kind
    size_t keptBytes_ = 0;
};

class TcpListener : public Listener {
public:
    TcpListener(int fd, const std::string &portstr) : fd_(fd), portstr_(portstr) {}
    ~TcpListener() { ::close(fd_); }

    virtual Stream *accept(bool blocking) {
        int flags = fcntl(fd_, F_GETFL, 0);
        fcntl(fd_, F_SETFL, blocking ? (flags & ~O_NONBLOCK) : (flags | O_NONBLOCK));
        sockaddr_storage addr;
        socklen_t addrlen = sizeof(addr);
        int s = ::accept(fd_, (sockaddr *)&addr, &addrlen);
        fcntl(fd_, F_SETFL, flags & ~O_NONBLOCK);
        if (s < 0) {
            if (errno != EWOULDBLOCK && errno != EAGAIN) {
                perror("wcnet accept failed");
            }
            return NULL;
        }
        if (TcpStream::accepted_open() >= kAcceptedMost) {
            wclog(1, "%d connections are open already: one more turned away", (int)kAcceptedMost);
            ::close(s);
            return NULL;
        }
        return new TcpStream(s, true);
    }

    virtual std::string describe() const { return "tcp port " + portstr_; }

private:
    int fd_;
    std::string portstr_;
};

Listener *tcp_listen(const char *portstr) {
    struct addrinfo hints, *res0 = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = PF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;
    int err = getaddrinfo(NULL, portstr, &hints, &res0);
    if (err) {
        wclog(0, "getaddrinfo: %s", gai_strerror(err));
        return NULL;
    }
    int s = -1;
    for (struct addrinfo *res = res0; res; res = res->ai_next) {
        s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
        if (s < 0) {
            continue;
        }
        int enable = 1;
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &enable, sizeof(enable));
        if (bind(s, res->ai_addr, res->ai_addrlen) < 0 || listen(s, 5) < 0) {
            perror("wcnet bind/listen");
            ::close(s);
            s = -1;
            continue;
        }
        break;
    }
    freeaddrinfo(res0);
    if (s < 0) {
        return NULL;
    }
    return new TcpListener(s, portstr);
}

Stream *tcp_connect(const char *host, const char *portstr) {
    struct addrinfo hints, *res0 = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = PF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    int err = getaddrinfo(host, portstr, &hints, &res0);
    if (err) {
        wclog(0, "getaddrinfo %s: %s", host, gai_strerror(err));
        return NULL;
    }
    int s = -1;
    for (struct addrinfo *res = res0; res; res = res->ai_next) {
        s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
        if (s < 0) {
            continue;
        }
        if (connect(s, res->ai_addr, res->ai_addrlen) < 0) {
            ::close(s);
            s = -1;
            continue;
        }
        break;
    }
    freeaddrinfo(res0);
    if (s < 0) {
        return NULL;
    }
    return new TcpStream(s);
}

}  // namespace wc
