#include "utils/network_abi.h"
#include <stdio.h>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include "fakeranks.h"
#include "utils/module.h"
#include "schemasystem/schemasystem.h"
#include "khook_helpers.h"
#include "utils/deferred_lookup.h"
#include "utils/scoreboard.h"
#include "cs2_sdk/entity/cbaseplayerpawn.h"
#include "cs2_sdk/entity/ccsplayercontroller.h"
#include "cs2_sdk/entity/cbaseplayercontroller.h"
#include <networksystem/inetworkserializer.h>
#include <networksystem/inetworkmessages.h>
#include <networksystem/inetchannel.h>
#include "protobuf/generated/cstrike15_usermessages.pb.h"


KHOOK_VIRTUAL(GameFrame, &ISource2Server::GameFrame, g_pSource2Server, nullptr, Hook_GameFrame_Post);
KHOOK_VIRTUAL(StartupServer, &INetworkServerService::StartupServer, g_pNetworkServerService, nullptr, Hook_StartupServer_Post);

FakeRank_RevealAll g_FakeRanks;
PLUGIN_EXPOSE(FakeRank_RevealAll, g_FakeRanks);

CGlobalVars* g_pGlobals = nullptr;
CEntitySystem* g_pEntitySystem = nullptr;
IGameEventSystem* g_pGameEventSystem = nullptr;

static constexpr char kVersion[] = "1.1.8-14201";
static ScoreboardState<ABSOLUTE_PLAYER_LIMIT> g_scoreboard;
static_assert(PlayerButtons_t::Scoreboard == decltype(g_scoreboard)::Button);
static DeferredLookup<NetMessageInfo_t> g_RankRevealMessage;
static bool g_bWarnedMissingMessage = false;
static unsigned long long g_nFrames = 0, g_nRevealRecipients = 0;
static unsigned long long g_nPolls = 0, g_nPosts = 0, g_nAllocationFailures = 0;
static bool g_bPaused = false;

static std::optional<int32_t> g_connectedOffset;
static DeferredLookup<int32_t> g_connectedLookup;
struct MovementOffsets { int32_t pawn, movement, buttons; };
static MovementOffsets g_movementOffsets;
static DeferredLookup<MovementOffsets> g_movementLookup;

static std::optional<int32_t> FindField(const char* className, const char* fieldName)
{
    if (auto key = schema::TryGetOffset(className, hash_32_fnv1a_const(className), hash_32_fnv1a_const(fieldName)))
        return key->offset;
    return std::nullopt;
}

static const int32_t* ResolveConnectionField()
{
    if (auto* offset = g_connectedLookup.Get()) return offset;
    const auto attempts = g_connectedLookup.Attempts();
    auto* offset = g_connectedLookup.Resolve(Plat_FloatTime(), []() -> int32_t* {
        g_connectedOffset = FindField("CBasePlayerController", "m_iConnected");
        return g_connectedOffset ? &*g_connectedOffset : nullptr;
    });
    if (!offset && attempts == 0)
        Warning("[FakeRanks] Waiting for schema field CBasePlayerController::m_iConnected.\n");
    return offset;
}

static const MovementOffsets* ResolveMovementFields()
{
    if (auto* offsets = g_movementLookup.Get()) return offsets;
    const auto attempts = g_movementLookup.Attempts();
    auto* offsets = g_movementLookup.Resolve(Plat_FloatTime(), []() -> MovementOffsets* {
        const auto pawn = FindField("CBasePlayerController", "m_hPawn");
        const auto movement = FindField("CBasePlayerPawn", "m_pMovementServices");
        const auto buttons = FindField("CPlayer_MovementServices", "m_nButtons");
        const auto states = FindField("CInButtonState", "m_pButtonStates");
        if (!pawn || !movement || !buttons || !states) return nullptr;
        g_movementOffsets = {*pawn, *movement, *buttons + *states};
        return &g_movementOffsets;
    });
    if (!offsets && attempts == 0)
        Warning("[FakeRanks] Waiting for schema fields for scoreboard input.\n");
    return offsets;
}

template <typename T> static const T& ReadField(const void* instance, int32_t offset)
{
    return *reinterpret_cast<const T*>(static_cast<const unsigned char*>(instance) + offset);
}

static bool IsConnected(const CCSPlayerController* controller, int32_t offset)
{
    return controller && ReadField<PlayerConnectedState>(controller, offset) == PlayerConnectedState::PlayerConnected;
}

static void ResetButtons()
{
    g_scoreboard.Reset();
}

static void ResetMessage()
{
    g_RankRevealMessage.Reset();
    g_bWarnedMissingMessage = false;
}

static NetMessageInfo_t* ResolveRankRevealMessage()
{
    if (auto* cached = g_RankRevealMessage.Get()) return cached;

    auto* message = g_RankRevealMessage.Resolve(Plat_FloatTime(), []() -> NetMessageInfo_t* {
        // ID lookup avoids depending on the registry's name prefix.
        auto* found = g_pNetworkMessages->FindNetworkMessageById(CS_UM_ServerRankRevealAll);
        auto valid = [](const NetMessageInfo_t* descriptor) {
            if (!descriptor || descriptor->GetMessageId() != CS_UM_ServerRankRevealAll ||
                !descriptor->m_pfnAllocateMessage) return false;
            const char* name = descriptor->GetName();
            return name && (std::strcmp(name, "ServerRankRevealAll") == 0 ||
                            std::strcmp(name, "CCSUsrMsg_ServerRankRevealAll") == 0);
        };
        if (!valid(found)) found = g_pNetworkMessages->FindNetworkMessagePartial("ServerRankRevealAll");
        if (!valid(found)) return nullptr;
        Msg("[FakeRanks] Rank reveal message ready: %s (lookup attempts: %u)\n",
            found->GetName(), g_RankRevealMessage.Attempts());
        return found;
    });
    if (!message && !g_bWarnedMissingMessage && g_RankRevealMessage.Attempts() >= 10)
    {
        Warning("[FakeRanks] Rank reveal message not registered yet (ID 350/name lookup). Retrying; run fakeranks_status for diagnostics.\n");
        g_bWarnedMissingMessage = true;
    }
    return message;
}

static bool SendRankReveal(NetMessageInfo_t* descriptor, CRecipientFilter& filter, int recipientCount)
{
    if (!descriptor || recipientCount == 0) return false;
    CNetMessage* message = descriptor->AllocateMessage();
    if (!message)
    {
        ++g_nAllocationFailures;
        return false;
    }
    g_pGameEventSystem->PostEventAbstract(0, false, &filter, descriptor, message, 0);
    delete message;
    ++g_nPosts;
    g_nRevealRecipients += recipientCount;
    return true;
}

CON_COMMAND_F(fakeranks_status, "Print FakeRanks runtime diagnostics (server console only)", FCVAR_GAMEDLL)
{
    if (context.GetPlayerSlot().Get() != -1) return;
    Msg("[FakeRanks] version=%s paused=%d globals=%d entities=%d message=%s attempts=%u frames=%llu tab_presses=%llu sent_recipients=%llu schema=%s polls=%llu posts=%llu allocation_failures=%llu\n",
        kVersion, g_bPaused, g_pGlobals != nullptr, g_pEntitySystem != nullptr,
        g_RankRevealMessage.Get() ? "ready" : "waiting", g_RankRevealMessage.Attempts(),
        g_nFrames, g_scoreboard.presses, g_nRevealRecipients,
        g_connectedLookup.Get() && g_movementLookup.Get() ? "ready" : "waiting",
        g_nPolls, g_nPosts, g_nAllocationFailures);
}

CON_COMMAND_F(fakeranks_reveal, "Send rank reveal to a connected player: fakeranks_reveal <slot 0-based> (server console only)", FCVAR_GAMEDLL)
{
    if (context.GetPlayerSlot().Get() != -1) return;
    if (args.ArgC() != 2 || !g_pGlobals || !g_pEntitySystem)
    {
        Msg("[FakeRanks] Usage on a running map: fakeranks_reveal <slot 0-based>\n");
        return;
    }
    char* end = nullptr;
    long slot = std::strtol(args[1], &end, 10);
    if (end == args[1] || *end || slot < 0 || slot >= std::min(g_pGlobals->maxClients, ABSOLUTE_PLAYER_LIMIT))
    {
        Msg("[FakeRanks] Invalid player slot.\n");
        return;
    }
    auto* controller = static_cast<CCSPlayerController*>(g_pEntitySystem->GetEntityInstance(CEntityIndex(slot + 1)));
    const auto* connectedOffset = ResolveConnectionField();
    if (!connectedOffset)
    {
        Msg("[FakeRanks] Connection schema unavailable.\n");
        return;
    }
    if (!IsConnected(controller, *connectedOffset))
    {
        Msg("[FakeRanks] No connected player in this slot.\n");
        return;
    }
    CRecipientFilter filter;
    filter.AddRecipient(CPlayerSlot(slot));
    Msg("[FakeRanks] Manual reveal for slot %ld: %s\n", slot, SendRankReveal(ResolveRankRevealMessage(), filter, 1) ? "posted" : "message unavailable");
}

CGlobalVars* GetGameGlobals()
{
    CNetworkGameServerBase* srv = g_pNetworkServerService->GetIGameServer();

    return srv ? srv->GetGlobals() : nullptr;
}



std::vector<CKHookBase*>& GetKHookList()
{
    static std::vector<CKHookBase*> s_vecSigHooks;
    return s_vecSigHooks;
}

bool FakeRank_RevealAll::Load(PluginId id, ISmmAPI* ismm, char* error, size_t maxlen, bool late)
{
    PLUGIN_SAVEVARS();

    GET_V_IFACE_ANY(GetServerFactory, g_pSource2Server, ISource2Server, SOURCE2SERVER_INTERFACE_VERSION);
    GET_V_IFACE_CURRENT(GetEngineFactory, g_pSchemaSystem, ISchemaSystem, SCHEMASYSTEM_INTERFACE_VERSION);
    GET_V_IFACE_CURRENT(GetEngineFactory, g_pNetworkMessages, INetworkMessages, NETWORKMESSAGES_INTERFACE_VERSION);
    GET_V_IFACE_CURRENT(GetEngineFactory, g_pGameEventSystem, IGameEventSystem, GAMEEVENTSYSTEM_INTERFACE_VERSION);
    GET_V_IFACE_CURRENT(GetEngineFactory, g_pNetworkServerService, INetworkServerService, NETWORKSERVERSERVICE_INTERFACE_VERSION);
    GET_V_IFACE_CURRENT(GetEngineFactory, g_pGameResourceServiceServer, IGameResourceService, GAMERESOURCESERVICESERVER_INTERFACE_VERSION);
    GET_V_IFACE_CURRENT(GetEngineFactory, g_pCVar, ICvar, CVAR_INTERFACE_VERSION);

    // User messages may only be registered after Load(). Resolve from GameFrame.
    ResetMessage();
    g_nFrames = g_scoreboard.presses = g_nRevealRecipients = 0;
    g_nPolls = g_nPosts = g_nAllocationFailures = 0;

    g_SMAPI->AddListener(this, this);

    // Constructing KHook::Virtual does not attach it to an engine instance.
    for (auto* hook : GetKHookList()) hook->Add();
    ResetButtons();
    g_bPaused = false;

    ConVar_Register(FCVAR_RELEASE | FCVAR_GAMEDLL);

    if (late)
    {
        g_pEntitySystem = GameEntitySystem();
        g_pGlobals = GetGameGlobals();
    }

    return true;
}

bool FakeRank_RevealAll::Unload(char* error, size_t maxlen)
{
    for (auto* hook : GetKHookList()) hook->Remove();
    ConVar_Unregister();
    g_connectedLookup.Reset();
    g_movementLookup.Reset();
    g_pEntitySystem = nullptr;
    g_pGlobals = nullptr;
    ResetMessage();
    ResetButtons();
    return true;
}

KHook::Return<void> Hook_StartupServer_Post(INetworkServerService* pThis, const GameSessionConfiguration_t& config, ISource2WorldSession*, const char*)
{
    g_pEntitySystem = GameEntitySystem();
    g_pGlobals = GetGameGlobals();
    ResetButtons();
    ResetMessage();
    return { KHook::Action::Ignore };
}

KHook::Return<void> Hook_GameFrame_Post(ISource2Server* pThis, bool simulating, bool bFirstTick, bool bLastTick)
{
    ++g_nFrames;
    if (g_bPaused || !g_pEntitySystem || !g_pGlobals) return { KHook::Action::Ignore };
    // Preserve upstream's polling cadence: inspect TAB every twelfth tick.
    if (g_pGlobals->tickcount % decltype(g_scoreboard)::PollInterval != 0) return { KHook::Action::Ignore };
    auto* descriptor = ResolveRankRevealMessage();
    const auto* connectedOffset = ResolveConnectionField();
    const auto* offsets = ResolveMovementFields();
    if (!connectedOffset || !offsets) return { KHook::Action::Ignore };

    ++g_nPolls;
    CRecipientFilter filter;
    g_scoreboard.Poll(g_pGlobals->maxClients, descriptor != nullptr,
        [&](int slot) -> std::optional<uint32_t> {
            auto* controller = static_cast<CCSPlayerController*>(g_pEntitySystem->GetEntityInstance(CEntityIndex(slot + 1)));
            if (!IsConnected(controller, *connectedOffset)) return std::nullopt;

            const auto* pawn = ReadField<CHandle<CBasePlayerPawn>>(controller, offsets->pawn).Get();
            const auto* movement = pawn ? ReadField<CPlayer_MovementServices*>(pawn, offsets->movement) : nullptr;
            if (!movement || !(ReadField<uint64_t>(movement, offsets->buttons) & PlayerButtons_t::Scoreboard))
                return std::nullopt;

            return controller->GetRefEHandle().ToInt();
        },
        [&](int slot) { filter.AddRecipient(CPlayerSlot(slot)); },
        [&](int recipients) { return SendRankReveal(descriptor, filter, recipients); });
    return { KHook::Action::Ignore };
}

void FakeRank_RevealAll::AllPluginsLoaded() {}

void FakeRank_RevealAll::OnLevelInit(
    char const* pMapName, char const* pMapEntities, char const* pOldLevel, char const* pLandmarkName, bool loadGame, bool background)
{
}

void FakeRank_RevealAll::OnLevelShutdown()
{
    g_pEntitySystem = nullptr;
    g_pGlobals = nullptr;
    ResetButtons();
    ResetMessage();
}

bool FakeRank_RevealAll::Pause(char* error, size_t maxlen) { g_bPaused = true; ResetButtons(); return true; }

bool FakeRank_RevealAll::Unpause(char* error, size_t maxlen) { g_bPaused = false; ResetButtons(); return true; }

const char* FakeRank_RevealAll::GetLicense() { return "GPLv3"; }

const char* FakeRank_RevealAll::GetVersion() { return kVersion; }

const char* FakeRank_RevealAll::GetDate() { return __DATE__; }

const char* FakeRank_RevealAll::GetLogTag() { return "FakeRanks"; }

const char* FakeRank_RevealAll::GetAuthor() { return "Cruze"; }

const char* FakeRank_RevealAll::GetDescription() { return "Reveals all fake ranks"; }

const char* FakeRank_RevealAll::GetName() { return "FakeRanks - Reveal All"; }

const char* FakeRank_RevealAll::GetURL() { return "https://github.com/koiie111/FakeRanks-RevealAll"; }
