#include "rawframe/composition/composition.h"
#include "rawframe/execution/time.h"
#include "rawframe/network/transport.h"
#include "rawframe/world_replication/traffic.h"
#include "rawframe/world_runtime/component_fields.h"
#include "rawframe/world_runtime/debugging.h"
#include "rawframe/world_runtime/simulation.h"
#include "rawframe/world_tooling/direct.h"
#include "rawframe/world_tooling/errors.h"
#include "rawframe/world_tooling/registrar.h"
#include "rawframe/world_tooling/server.h"

#include <algorithm>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>

namespace rawframe::world_tooling {

namespace {

using diagnostics::EventIdentity;

constexpr EventIdentity kListening{"tooling", "listening"};
constexpr EventIdentity kSummary{"tooling", "summary"};

// A client has no simulation of its own, and a preview's endpoint reads no
// World. A Runtime run in its host's own process is lent where its host
// reaches it.
constexpr std::string_view kMaybe[] = {world_runtime::kSimulation.name,
                                       kDirectTooling.name,
                                       network::kTransport.name,
                                       world_runtime::kComponentFields.name,
                                       kPreviewer.name,
                                       world_runtime::kPicking.name,
                                       world_runtime::kDebugging.name,
                                       world_replication::kReplicationTraffic.name,
                                       composition::kStopRequest.name};

/// A token file's bytes at most.
constexpr std::size_t kMaximumTokenBytes = 4096;

std::unexpected<result::Error> misconfigured(std::string_view why) {
    return result::fail(result::ErrorClass::InvalidArgument, kToolingDomain, code(ToolingError::Configuration), why);
}

/// The token a file holds: its first line, without the line feed.
result::Result<std::string> tokenFrom(const std::string& path) {
    std::FILE* file = std::fopen(path.c_str(), "rb");
    if (file == nullptr) {
        return misconfigured("tooling.token_file cannot be opened");
    }
    std::string text(kMaximumTokenBytes + 1, '\0');
    const std::size_t kRead = std::fread(text.data(), 1, text.size(), file);
    const bool kFailed = std::ferror(file) != 0;
    std::fclose(file);
    if (kFailed || kRead > kMaximumTokenBytes) {
        return misconfigured("tooling.token_file cannot be read, or is too large");
    }
    text.resize(kRead);
    text.resize(std::min(text.find('\n'), text.size()));
    if (!text.empty() && text.back() == '\r') {
        text.pop_back();
    }
    return text;
}

class EndpointParticipant final : public composition::Participant, public DirectEndpoint {
public:
    /// Serves at `endpoint` where one is named, and through `direct` where
    /// the host lends it; at least one is.
    result::Status load(composition::ParticipantContext& context, std::string endpoint, DirectTooling* direct) {
        endpoint_ = std::move(endpoint);
        direct_ = direct;
        if (context.has(world_runtime::kSimulation.name)) {
            RAWFRAME_TRY_ASSIGN(simulation_, context.capability(world_runtime::kSimulation));
        }
        if (context.has(kPreviewer.name)) {
            RAWFRAME_TRY_ASSIGN(settings_.previewer, context.capability(kPreviewer));
        }
        previews_ = settings_.previewer != nullptr;
        ToolingSettings settings = std::move(settings_);
        if (!endpoint_.empty()) {
            if (!context.has(network::kTransport.name)) {
                return misconfigured("a tooling endpoint needs a transport");
            }
            const auto kTokenFile = context.configuration().path("tooling.token_file");
            if (!kTokenFile.has_value()) {
                return misconfigured("a tooling endpoint needs tooling.token_file");
            }
            RAWFRAME_TRY_ASSIGN(settings.token, tokenFrom(std::string{*kTokenFile}));
        }
        // Grants are words apart by spaces: inspect, and view.
        const std::string kGrants{context.configuration().text("tooling.grants").value_or("inspect")};
        std::size_t at = 0;
        while (at < kGrants.size()) {
            const std::size_t kEnd = std::min(kGrants.find(' ', at), kGrants.size());
            const std::string_view kGrant{kGrants.data() + at, kEnd - at};
            if (kGrant == "inspect") {
                settings.grants.inspect = true;
            } else if (kGrant == "view") {
                settings.grants.view = true;
            } else if (kGrant == "debug") {
                settings.grants.debug = true;
            } else if (kGrant == "run") {
                settings.grants.run = true;
            } else if (!kGrant.empty()) {
                return misconfigured("tooling.grants names inspect, view, debug, and run, apart by spaces");
            }
            at = kEnd + 1;
        }
        if (context.has(world_runtime::kComponentFields.name)) {
            RAWFRAME_TRY_ASSIGN(settings.fields, context.capability(world_runtime::kComponentFields));
        }
        if (settings.grants.run) {
            settings.simulation = simulation_;
        }
        if (context.has(world_replication::kReplicationTraffic.name)) {
            RAWFRAME_TRY_ASSIGN(settings.traffic, context.capability(world_replication::kReplicationTraffic));
        }
        if (context.has(world_runtime::kPicking.name)) {
            RAWFRAME_TRY_ASSIGN(settings.picking, context.capability(world_runtime::kPicking));
        }
        if (settings.grants.debug && context.has(world_runtime::kDebugging.name)) {
            RAWFRAME_TRY_ASSIGN(settings.debugging, context.capability(world_runtime::kDebugging));
            debugging_ = settings.debugging;
            if (context.has(composition::kStopRequest.name)) {
                RAWFRAME_TRY_ASSIGN(stopRequest_, context.capability(composition::kStopRequest));
            }
        }
        if (endpoint_.empty()) {
            RAWFRAME_TRY_ASSIGN(server_, ToolingServer::direct(std::move(settings)));
            return {};
        }
        RAWFRAME_TRY_ASSIGN(const std::uint64_t kClients,
                            context.configuration().unsignedInteger("tooling.maximum_clients", 4));
        if (kClients == 0 || kClients > 16) {
            return misconfigured("tooling.maximum_clients is 1 to 16");
        }
        RAWFRAME_TRY_ASSIGN(network::Transport * transport, context.capability(network::kTransport));
        RAWFRAME_TRY_ASSIGN(provider_, transport->provider(toolingProfile(static_cast<std::size_t>(kClients))));
        RAWFRAME_TRY_ASSIGN(server_, ToolingServer::create(*provider_, std::move(settings)));
        return {};
    }

    std::string answer(std::string_view record, bool& ended) override {
        return server_->answerDirect(record,
                                     simulation_ != nullptr ? simulation_->world() : nullptr,
                                     simulation_ != nullptr ? simulation_->tick() : world::TickIndex{},
                                     ended);
    }

    result::Status start(composition::ParticipantContext& context) noexcept override {
        emitter_ = context.emitter();
        if (server_ == nullptr) {
            return {};
        }
        // A tool is answered in another phase what the frames drew, and moves
        // the preview they are drawn through.
        context.keepInRow(previews_);
        if (direct_ != nullptr) {
            direct_->reach(this);
        }
        if (provider_ == nullptr) {
            return {};
        }
        RAWFRAME_TRY(provider_->listen(network::Endpoint{endpoint_}));
        // A stopped game is served from inside its tick until a debugger
        // says to carry on.
        if (debugging_ != nullptr) {
            // A Host asked to stop carries on, so it can drain.
            debugging_->whileStopped([this] {
                return server_->serveStopped(clock_.now()) || (stopRequest_ != nullptr && stopRequest_->requested());
            });
        }
        emitter_.log(diagnostics::Severity::Info,
                     kListening,
                     "the tooling endpoint is listening",
                     {diagnostics::field("endpoint", std::string_view{endpoint_})});
        return {};
    }

    void runHostPhase(composition::HostPhase, const composition::HostFrame& frame) noexcept override {
        if (server_ != nullptr) {
            server_->serve(simulation_ != nullptr ? simulation_->world() : nullptr,
                           simulation_ != nullptr ? simulation_->tick() : world::TickIndex{},
                           frame.now);
        }
    }

    void stop() noexcept override {
        if (server_ == nullptr) {
            return;
        }
        if (direct_ != nullptr) {
            direct_->reach(nullptr);
        }
        const ToolingServer::Statistics kStatistics = server_->statistics();
        emitter_.log(diagnostics::Severity::Info,
                     kSummary,
                     "tooling endpoint totals",
                     {diagnostics::field("accepted", kStatistics.accepted),
                      diagnostics::field("admitted", kStatistics.admitted),
                      diagnostics::field("refused", kStatistics.refused),
                      diagnostics::field("records", kStatistics.records)});
        if (debugging_ != nullptr) {
            debugging_->whileStopped({});
        }
        server_.reset();
        provider_.reset();
    }

private:
    std::string endpoint_;
    DirectTooling* direct_ = nullptr;
    world_runtime::Simulation* simulation_ = nullptr;
    ToolingSettings settings_;
    bool previews_ = false;
    std::unique_ptr<network::Provider> provider_;
    std::unique_ptr<ToolingServer> server_;
    world_runtime::Debugging* debugging_ = nullptr;
    composition::StopRequest* stopRequest_ = nullptr;
    execution::SteadyClock clock_;
    diagnostics::Emitter emitter_;
};

result::Result<composition::ParticipantOwner> makeEndpoint(composition::ParticipantContext& context) noexcept {
    auto participant = std::make_unique<EndpointParticipant>();
    const auto kEndpoint = context.configuration().text("tooling.endpoint");
    DirectTooling* direct = nullptr;
    if (context.has(kDirectTooling.name)) {
        RAWFRAME_TRY_ASSIGN(direct, context.capability(kDirectTooling));
    }
    if (kEndpoint.has_value() || direct != nullptr) {
        RAWFRAME_TRY(participant->load(context, std::string{kEndpoint.value_or("")}, direct));
    }
    return composition::ParticipantOwner{participant.release()};
}

} // namespace

void registerParticipants(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "rawframe.tooling.endpoint",
        .factory = &makeEndpoint,
        .scope = composition::LifetimeScope::World,
        .optionalCapabilities = kMaybe,
        // Its stop logs and lets its provider go; a client's composition,
        // where it waits unselected, has little shutdown budget to spare.
        // It closes its QUIC connections as replication does, a debugger
        // still connected among them, so it has replication's budget: 20
        // milliseconds overran under the thread sanitizer.
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(100)},
        .observabilityIdentity = "tooling.endpoint",
        .budgetOwner = "network",
        .hostPhases = composition::hostPhaseBit(composition::HostPhase::Ingress),
    });
}

} // namespace rawframe::world_tooling
