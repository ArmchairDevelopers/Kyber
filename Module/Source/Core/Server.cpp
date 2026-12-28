// Copyright Armchair Developers / Sean Kahler. Licensed under GPLv3.

#include <Core/Server.h>

#include <Core/Program.h>
#include <Hook/HookManager.h>
#include <Base/Log.h>
#include <Utilities/MemoryUtils.h>
#include <SDK/TypeInfo.h>
#include <SDK/SDK.h>
#include <SDK/Funcs.h>
#include <Utilities/PlatformUtils.h>
#include <Utilities/StringUtils.h>
#include <Entity/KyberSettings.h>

#include <algorithm>
#include <fstream>
#include <stdlib.h>
#include <ws2tcpip.h>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <cstdio>
#include <thread>
#include <cstring>

#define OFFSET_SERVER_CONSTRUCTOR HOOK_OFFSET(0x140BC6370)
#define OFFSET_SERVER_START HOOK_OFFSET(0x140BD17E0)
#define OFFSET_SERVER_UPDATEPASSPREFRAME HOOK_OFFSET(0x146860470)
#define OFFSET_SERVERLEVEL_UPDATELOAD HOOK_OFFSET(0x140BD3360)

#define OFFSET_SERVERPLAYER_SETTEAMID HOOK_OFFSET(0x140BE9C10)
#define OFFSET_SERVERPLAYER_LEAVEINGAME HOOK_OFFSET(0x146876310)
#define OFFSET_SERVERPLAYER_DISCONNECT HOOK_OFFSET(0x140BDDBE0)

#define OFFSET_SERVERPEER_DELETECONNECTION HOOK_OFFSET(0x146C3A900)

#define OFFSET_SERVERCONNECTION_DISCONNECT HOOK_OFFSET(0x140BF01D0)
#define OFFSET_SERVERCONNECTION_KICKPLAYER HOOK_OFFSET(0x14688DB50)
#define OFFSET_SERVERCONNECTION_ONCREATEPLAYERMESSAGE HOOK_OFFSET(0x140BF33B0)

#define OFFSET_SERVERPLAYERMANAGER_DELETEPLAYER HOOK_OFFSET(0x140BDD950)

#define OFFSET_APPLY_SETTINGS HOOK_OFFSET(0x1401B31B0)

#define OFFSET_SERVER_PATCH 0x140A92F71

namespace Kyber
{
static bool IsOnlineMode()
{
    const char* onlineMode = std::getenv("KYBER_ONLINE_MODE");
    if (onlineMode != nullptr)
    {
        return std::string(onlineMode) == "1";
    }

    return true;
}

void ServerLoadLevelMessagePostHk(LevelSetup* levelSetup, bool fadeOut, bool forceReloadResources)
{
    static const auto trampoline = HookManager::Call(ServerLoadLevelMessagePostHk);
    if (levelSetup == nullptr || levelSetup->Name == nullptr)
    {
        KYBER_LOG(Warning, "[Server] Ignoring ServerLoadLevelMessage_post with null levelSetup/Name");
        return;
    }

    std::string initialStartPoint = levelSetup->InitialStartPoint ? levelSetup->InitialStartPoint : "";
    std::string initialSubLevel = levelSetup->InitialDSubLevel ? levelSetup->InitialDSubLevel : "";

    if (g_program->m_server != nullptr)
    {
        if (!g_program->m_server->m_levelLoaded)
        {
            MutexGuard<LoadLevelRequest> requestGuard = g_program->m_server->m_latestLoadLevelRequest.Lock();

            requestGuard->level = levelSetup->Name;
            const char* gameMode = levelSetup->GetInclusionOption("GameMode");
            requestGuard->mode = gameMode != nullptr ? gameMode : "";

            KYBER_LOG(Debug, "[Server] Put level setup in queue: " << requestGuard->level << " " << requestGuard->mode);
            return;
        }

        g_program->m_server->m_levelLoaded = false;
        g_program->m_server->m_levelCompleting = false;
    }

    KYBER_LOG(Info, "[Server] Loading level " << levelSetup->Name << " [InitialStartPoint: " << initialStartPoint << ", InitialDSubLevel: "
                                              << initialSubLevel << ", LevelSetup: " << std::hex << levelSetup << "]");

    trampoline(levelSetup, fadeOut, forceReloadResources);
}

void InitLevelSetup(LevelSetup* levelSetup, const char* level, const char* mode, const char* startPoint, const char* initialSubLevel)
{
    KYBER_LOG(Info, "[Server] Loading level '" << level << "'"
                                               << " with mode '" << (mode != nullptr ? mode : "none") << "'");

    if (g_program->m_scriptManager != nullptr)
    {
        g_program->m_scriptManager->GetEventManager().Fire("Level:Loaded", level, mode);
    }

    g_program->m_server->m_currentLevel = level;
    g_program->m_server->m_currentMode = mode != nullptr ? mode : "";

    levelSetup->Init();
    levelSetup->Name = StringUtils::CopyWithArena(level);

    if (mode != nullptr)
    {
        levelSetup->SetInclusionOption("GameMode", mode);
    }
    else
    {
        return;
    }

    // Below is campaign map testing, breaks dedicated server start points
    if (strcmp(mode, "Campaign") != 0)
    {
        return;
    }

    if (strlen(initialSubLevel) != 0)
    {
        levelSetup->InitialStartPoint = StringUtils::CopyWithArena(startPoint);
    }

    levelSetup->InitialDSubLevel = StringUtils::CopyWithArena(initialSubLevel);
}

Server::Server()
    : m_socketManager()
    , m_natClient(nullptr)
    , m_playerManager(nullptr)
    , m_persistenceManager(new PersistenceManager())
    , m_eventManager(new EventManager())
    , m_squadManager(nullptr)
    , m_chatFilter(ChatFilter())
    , m_socketSpawnInfo(SocketSpawnInfo(false, "", "", ""))
    , m_serverInstance(nullptr)
    , m_onlineMode(IsOnlineMode())
    , m_lanMode(!IsOnlineMode())
    , m_runningHosted(false)
    , m_restarting(false)
    , m_hooksRemoved(false)
    , m_levelLoaded(false)
    , m_levelCompleting(false)
    , m_latestLoadLevelRequest(LoadLevelRequest())
{
    m_squadManager = new ServerSquadManager(m_eventManager);
    m_eventManager->RegisterListener<MainLoopInitStartServerEvent>(this);

    // Using the dirty sock socket manager makes KYBER servers compatible with non-kyber battlefront clients
    bool useDirtySockSocketManager = std::getenv("KYBER_USE_DIRTY_SOCK") != nullptr;
    if (useDirtySockSocketManager)
    {
        // Lazy loaded in InitDedicatedServer
        m_socketManager = nullptr;
    }
    else
    {
        m_socketManager = new SocketManager(ProtocolDirection::Clientbound, SocketSpawnInfo());
    }
}

Server::~Server()
{
    KYBER_LOG(Debug, "[Server] Destroying");
}

bool Server::IsRunning()
{
    return m_runningHosted || g_program->m_isDedicatedServer;
}

void Server::Initialize()
{
    InitializeGameHooks();

    // Spaghetti code alert. m_hooksRemoved changes if the sockmanager
    // gets pushed in the ctor of the server so we will keep this here so
    // it properly sets the custom sockmanager
    if (!g_program->m_isDedicatedServer)
    {
        m_hooksRemoved = true;
    }

    InitializeGamePatches();

    m_persistenceManager->Initialize();
}

void Server::Start(const ServerCreationInfo& info, bool changeState)
{
    EnableGameHooks();

    NetworkSettings* networkSettings = Settings<NetworkSettings>("Network");
    networkSettings->MaxClientCount = info.maxPlayers;
    networkSettings->ServerPort = 25200;
    networkSettings->UseFrameManager = true;

    KYBER_LOG(Info, "[Server] Protocol Version " << networkSettings->ProtocolVersion << " TitleId " << networkSettings->TitleId);

    NetObjectSystemSettings* netObjectSettings = Settings<NetObjectSystemSettings>("NetObjectSystem");
    netObjectSettings->MaxServerConnectionCount = info.maxPlayers;
    // netObjectSettings->DeltaCompressionSettings.IsEnabled = false;

    ClientSettings* clientSettings = Settings<ClientSettings>("Client");
    clientSettings->FastExit = true;
    clientSettings->ServerIp = StringUtils::CopyWithArena("");

    GameSettings* gameSettings = Settings<GameSettings>("Game");
    gameSettings->Level = StringUtils::CopyWithArena(info.level);
    gameSettings->MaxSpectatorCount = 4;

    char* gameMode = StringUtils::CopyWithArena("GameMode=" + info.mode);
    gameSettings->DefaultLayerInclusion = gameMode;

    // Populate misc server details for potential usage in plugins
    ServerSettings* serverSettings = Settings<ServerSettings>("Server");
    serverSettings->ServerName = StringUtils::CopyWithArena(info.name.c_str());
    //serverSettings->ServerPassword = StringUtils::CopyWithArena(info.password.c_str());

    m_creationInfo = info;
    m_currentLevel = info.level;
    m_currentMode = info.mode;
    ClearLanBans();
    m_levelCompleting = false;
    {
        MutexGuard<LoadLevelRequest> requestGuard = m_latestLoadLevelRequest.Lock();
        requestGuard->level.clear();
        requestGuard->mode.clear();
    }

    g_program->m_server->Register(true);

    m_socketSpawnInfo = SocketSpawnInfo(false, "", m_serverId, "");

    if (m_runningHosted)
    {
        m_restarting = true;
    }

    if (changeState)
    {
        // Force
        m_levelLoaded = true;
        LoadNextLevel(info.level.c_str(), info.mode.c_str());
        // g_program->ChangeClientState(ClientState_Startup);
    }

    m_hooksRemoved = false;
    m_runningHosted = true;
    UpdateInfoSnapshot();
}

void Server::KickPlayer(ServerPlayer* player, const char* reason)
{
    if (player == nullptr)
    {
        return;
    }

    ServerGameContext* gameContext = GetServerGameContext();
    if (gameContext == nullptr || gameContext->m_serverPeer == nullptr)
    {
        KYBER_LOG(Warning, "[Server] Cannot kick player: server peer is unavailable");
        return;
    }

    ServerConnection* serverConnection = gameContext->m_serverPeer->GetConnectionForPlayer(player);
    if (serverConnection == nullptr)
    {
        KYBER_LOG(Warning, "[Server] Cannot kick player: no connection found");
        return;
    }

    const char* safeReason = reason != nullptr ? reason : "Kicked by admin";
    const char* safeName = player->m_name != nullptr ? player->m_name : "Unknown";
    serverConnection->SafeDisconnect(safeReason, SecureReason_KickedByAdmin);

    SendConsoleMessage(
        "Kicked " + std::string(safeName) + " (" + std::to_string(player->m_onlineId.m_nativeData) + ") from the server for reason: " + std::string(safeReason));
}

void Server::LoadNextLevel(
    const char* level, const char* mode, const char* startPoint, const char* initialSubLevel, bool updateServerBrowser)
{
    LevelSetup levelSetup;
    InitLevelSetup(&levelSetup, level, mode, startPoint, initialSubLevel);
    ServerLoadLevelMessage_post(&levelSetup, true, true);

    if (!updateServerBrowser || !m_onlineMode || m_serverId.empty())
    {
        return;
    }

    g_program->GetAPI()->GetServerBrowser()->UpdateServerLevelSetup(m_serverId, level, mode);
}

void Server::OnLevelLoaded()
{
    m_levelLoaded = true;
    m_levelCompleting = false;
    UpdateInfoSnapshot();

    LoadLevelRequest queuedRequest;
    {
        MutexGuard<LoadLevelRequest> requestGuard = m_latestLoadLevelRequest.Lock();

        if (!requestGuard->level.empty())
        {
            queuedRequest = *requestGuard;
            requestGuard->level.clear();
            requestGuard->mode.clear();
        }
    }

    if (!queuedRequest.level.empty())
    {
        LoadNextLevel(queuedRequest.level.c_str(), queuedRequest.mode.c_str());
        return;
    }

    KyberSettings* kyberSettings = Settings<KyberSettings>("Kyber");
    if (kyberSettings && kyberSettings->EnableShuffleTeams)
    {
        g_program->m_console->EnqueueCommand("Kyber.ShuffleTeams");
    }
}

const uint32_t kServerTeamAdminMarker = 19472;

bool ServerSendChatMessageHk(ChatChannel channel, const char* message, const ServerPlayer* player)
{
    static const auto trampoline = HookManager::Call(ServerSendChatMessageHk);
    if (message == nullptr || player == nullptr)
    {
        // uh oh?
        return false;
    }

    if (channel == ChatChannel_Admin && player->m_teamId != kServerTeamAdminMarker)
    {
        KYBER_LOG(Warning, "[Server] Player '" << player->m_name << "' (id: " << player->m_onlineId.m_nativeData
                                      << ") attempted to send admin chat message: " << message);
        return false;
    }

    if (g_program->m_scriptManager != nullptr && channel != ChatChannel_Admin)
    {
        g_program->m_scriptManager->GetEventManager().Fire("ServerPlayer:SendMessage", const_cast<ServerPlayer*>(player), message);
        if (g_program->m_scriptManager->GetEventManager().IsEventCancelled())
        {
            KYBER_LOG(Debug, "Lua event ServerPlayer:SendMessage cancelled");
            return false;
        }
    }

    return trampoline(channel, message, player);
}

void Server::BroadcastMessage(const std::string& message, const std::string& username, ChatChannel channel)
{
    char* dummyName = StringUtils::CopyWithArena(username, FB_SERVER_ARENA);

    ServerPlayer dummyPlayer;
    dummyPlayer.m_name = dummyName;
    dummyPlayer.m_teamId = kServerTeamAdminMarker;
    memset(dummyPlayer.m_onlineId.m_id, 0, sizeof(OnlineId::m_id));
    Server_sendChatMessage(channel, message.c_str(), &dummyPlayer);

    FB_SERVER_ARENA->free(dummyName);
}

void Server::SendChatMessage(ServerPlayer* player, const std::string& message)
{
    ServerPlayer dummyPlayer;
    dummyPlayer.m_name = "";
    dummyPlayer.m_teamId = kServerTeamAdminMarker;
    memset(dummyPlayer.m_onlineId.m_id, 0, sizeof(OnlineId::m_id));

    ServerConnection* serverConnection = GetServerGameContext()->m_serverPeer->GetConnectionForPlayer(player);
    serverConnection->SendChatMessage(ChatChannel_Admin, message.c_str(), dummyPlayer.m_onlineId);
}

// Unused
void Server::SetDedicatedCreationInfo(const ServerCreationInfo& info)
{
    if (!g_program->m_isDedicatedServer)
    {
        return;
    }

    m_creationInfo = info;
}

__int64 ServerCtorHk(void* inst, ServerSpawnInfo& info, SocketManager* socketManager)
{
    static const auto trampoline = HookManager::Call(ServerCtorHk);

    if (g_program->m_server->m_hooksRemoved)
    {
        return trampoline(inst, info, socketManager);
    }

    info.isLocalHost = false;

    if (g_program->m_isDedicatedServer)
    {
        ServerSettings* serverSettings = Settings<ServerSettings>("Server");
        serverSettings->ThreadingEnable = false;
        //  g_program->InitializeConsole();
    }

    g_program->m_server->m_playerManager = info.playerManager;
    g_program->m_server->m_serverInstance = inst;
    g_program->m_server->UpdateInfoSnapshot();
    KYBER_LOG(Info, "[Server] Constructing a " << info.tickFrequency << "hz server " << info.levelSetup.Name);
    
    if (g_program->m_scriptManager != nullptr)
    {
        g_program->m_scriptManager->GetEventManager().Fire("Server:Init");
    }

    return trampoline(inst, info, socketManager);
}

__int64 ServerStartHk(__int64 inst, ServerSpawnInfo& info, __int64 spawnOverrides, SocketManager* socketManager)
{
    static const auto trampoline = HookManager::Call(ServerStartHk);
    Server* server = g_program->m_server;

    KYBER_LOG(Info, "[Server] Starting server " << info.levelSetup.Name << " (Hooked: " << !server->m_hooksRemoved << ")");

    if (server->m_hooksRemoved)
    {
        return trampoline(inst, info, spawnOverrides, socketManager);
    }

    if (!g_program->m_isDedicatedServer && server->m_socketManager != nullptr)
    {
        socketManager = server->m_socketManager;
        socketManager->m_info = server->m_socketSpawnInfo;
        KYBER_LOG(Info, "[Server] Server is using custom socket manager");
    }

    __int64 result = trampoline(inst, info, spawnOverrides, socketManager);

    if (server->m_runningHosted && !server->m_hooksRemoved)
    {
        server->m_hooksRemoved = true;
        server->DisableGameHooks();
    }

    KYBER_LOG(Info, "[Server] Server started");

    return result;
}

__int64 SettingsManagerApplyHk(__int64 inst, __int64* a2, char* script, BYTE* a4)
{
    static const auto trampoline = HookManager::Call(SettingsManagerApplyHk);
    __int64 result = trampoline(inst, a2, script, a4);

    Settings<MeshStreamingSettings>("MeshStreaming")->PoolSize = 999999;

    WSGameSettings* wsSettings = Settings<WSGameSettings>("Whiteshark");
    //wsSettings->NoInteractivityTimeoutTime = 30.f; // Kick after inactive for 120s

    // Setting designed for bot balancer to ensure that AutoBalanceTeamsOnNeutral is never true.
    KyberSettings* kyberSettings = Settings<KyberSettings>("Kyber");
    if (kyberSettings != nullptr)
    {
        bool enableTeamBalancing = !kyberSettings->DisableTeamBalancing;
        wsSettings->AutoBalanceTeamsOnNeutral = enableTeamBalancing;
    }

    static bool s_disableForceDx11 = std::getenv("KYBER_EXPERIMENTAL_DISABLE_FORCE_DX11") != nullptr;
    if (!s_disableForceDx11)
    {
        GameRenderSettings* renderSettings = Settings<GameRenderSettings>("Render");
        renderSettings->Dx11Enable = true;
        renderSettings->DLISPEnable = false;
        renderSettings->Dx12UseProfileOptionEnable = false;
        renderSettings->Dx12Enable = false;
        renderSettings->DxrEnable = 0;
        renderSettings->DynamicResolutionScaleTargetTime = -1; // other dx12 stuff
        renderSettings->DynamicResolutionMaxStepCount = 0;
        renderSettings->HdrLiveGradingOverlayOpacity = 0.f;
        renderSettings->HdrOutputPreferCs = false;
        renderSettings->DrawHdrCalibrationScreen = false;
    }

    GlobalPostProcessSettings* postProcessSettings = Settings<GlobalPostProcessSettings>("PostProcess");
    if (postProcessSettings != nullptr)
    {
        postProcessSettings->ScreenSpaceRaytraceQuality = 4;
        postProcessSettings->ScreenSpaceRaytraceFullresEnable = true;
        postProcessSettings->SpriteDofHalfResolutionEnable = false;
    }

    static bool s_disableForceNoHDR = std::getenv("KYBER_EXPERIMENTAL_DISABLE_FORCE_NOHDR") != nullptr;
    BaseDisplaySettings* renderDeviceSettings = Settings<BaseDisplaySettings>("RenderDevice");
    if (renderDeviceSettings != nullptr && !s_disableForceNoHDR)
    {
        renderDeviceSettings->DisplayDynamicRange = 0; // DisplayDynamicRange_SDR
    }

    NetworkSettings* networkSettings = Settings<NetworkSettings>("Network");
    if (networkSettings != nullptr)
    {
        networkSettings->UseFrameManager = true;
    }

    return result;
}

void ServerPlayerSetTeamIdHk(ServerPlayer* inst, int teamId)
{
    static const auto trampoline = HookManager::Call(ServerPlayerSetTeamIdHk);
    trampoline(inst, teamId);

    if (inst != nullptr && !inst->IsAIPlayer())
    {
        if (g_program != nullptr && g_program->m_server != nullptr)
        {
            g_program->m_server->UpdateInfoSnapshot();
        }
        g_program->GetAPI()->GetServerManagement()->SendPlayerList();
    }
}

void PresenceBackendManagerAddBackendHk(void* inst, TypeObject* backend)
{
    static const auto trampoline = HookManager::Call(PresenceBackendManagerAddBackendHk);
    if (backend == nullptr)
    {
        KYBER_LOG(Debug, "[Presence] Registering null backend");
        return;
    }

    KYBER_LOG(Debug, "[Presence] Registering backend " << backend->getType()->getName());
    trampoline(inst, backend);
}

void LoadSomethingHk(void* a1, __int64 a2, __int64 a3, __int64 a4, __int64 a5, __int64 a6, void(__fastcall*** a7)(__int64), __int64 a8,
    __int64 a9, __int64 a10, char a11)
{
    static const auto trampoline = HookManager::Call(LoadSomethingHk);
    return trampoline(a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, false);
}

void OnlineServerPlayerExtentUpdateHk(OnlineServerPlayerExtent* inst, float deltaTime)
{
    static const auto trampoline = HookManager::Call(OnlineServerPlayerExtentUpdateHk);
    trampoline(inst, deltaTime);

    if (!inst->m_enableInactivityTimer)
    {
        return;
    }

    WSGameSettings* wsSettings = Settings<WSGameSettings>("Whiteshark");
    if (wsSettings->NoInteractivityTimeoutTime > 0 && inst->m_inactivityTime > wsSettings->NoInteractivityTimeoutTime)
    {
        ServerPlayer* player = inst->GetPlayer();
        if (player == nullptr)
        {
            return;
        }

        // Check if player is host
        if (g_program->m_server != nullptr && g_program->m_server->IsLocalHostPlayer(player))
        {
            return;
        }

        ServerGameContext* gameContext = g_program->m_server != nullptr ? g_program->m_server->GetServerGameContext() : nullptr;
        if (gameContext == nullptr || gameContext->m_serverPeer == nullptr)
        {
            return;
        }

        ServerConnection* serverConnection = gameContext->m_serverPeer->GetConnectionForPlayer(player);
        if (serverConnection == nullptr)
        {
            return;
        }

        serverConnection->SafeDisconnect("AFK timeout threshold exceeded.", SecureReason_InteractivityTimeout);

        const char* safeName = player->m_name != nullptr ? player->m_name : "Unknown";
        g_program->m_server->SendConsoleMessage(
            "Kicked " + std::string(safeName) + " (" + std::to_string(player->m_onlineId.m_nativeData) + ") for being inactive.");
    }
}

void* CreatePresenceBackendHk(__int64* a1, __int64 a2, int backend, __int64 a4, __int64 a5)
{
    static const auto trampoline = HookManager::Call(CreatePresenceBackendHk);
    KYBER_LOG(Trace, "[Presence] Creating presence with backend 0x" << std::hex << backend);

    // The game crashes without this, presumably trying to use a
    // Blaze presence backend for dedicated servers or something
    // which has been cooked out
    if (g_program->m_isDedicatedServer)
    {
        backend = 0xB8566ABC; // OnlineBackend_Local
        // backend = 0xDEBD4193; // OnlineBackend_Peer
    }

    // Online.IsServerPresenseEnable

    // NetObjectSystemSettings* netObjectSettings = Settings<NetObjectSystemSettings>("NetObjectSystem");
    // netObjectSettings->DeltaCompressionSettings.IsEnabled = false;

    return trampoline(a1, a2, backend, a4, a5);
}

SocketManager* GetSocketManagerHk(void* inst)
{
    g_program->m_server->m_socketManager->m_info = g_program->m_server->m_socketSpawnInfo;
    return g_program->m_server->m_socketManager;
}

bool MessageStreamAddMessageHk(void* inst, TypeObject* message)
{
    static const auto trampoline = HookManager::Call(MessageStreamAddMessageHk);
    KYBER_LOG(Debug, "[Engine] Sending message: " << message->getType()->getName());
    return trampoline(inst, message);
}

void ServerUpdatePassPreFrameHk(void* inst, const UpdateParameters& params)
{
    static const auto trampoline = HookManager::Call(ServerUpdatePassPreFrameHk);
    trampoline(inst, params);

    if (g_program->m_entityManager != nullptr)
    {
        g_program->m_entityManager->UpdateEntities(Realm_Server, params);
    }

    g_program->m_server->Heartbeat(params);
    g_threadExecutor->Process(GameThread_Server);
    g_program->m_server->m_eventManager->ProcessEventQueue();

    if (g_program->m_server->IsRunning())
    {
        static float s_snapshotTimer = 0.0f;
        s_snapshotTimer += params.simulationDeltaTime.toSecondsAsFloat();
        if (s_snapshotTimer >= 0.25f)
        {
            s_snapshotTimer = 0.0f;
            g_program->m_server->UpdateInfoSnapshot();
        }
        g_program->GetAPI()->Update();
    }

    if (g_program->m_scriptManager != nullptr)
    {
        g_program->m_scriptManager->GetEventManager().Fire("Server:UpdatePre", params.simulationDeltaTime.toSecondsAsFloat());
    }

    GenericUpdateManager::Get().Call(UpdateType_Server_PreFrame, params);
}

// Only for in-proc servers.
__int64 ServerLevelUpdateLoadHk(void* inst, __int64 loadInfo)
{
    static const auto trampoline = HookManager::Call(ServerLevelUpdateLoadHk);
    __int64 result = trampoline(inst, loadInfo);

    uint32_t loadState = *reinterpret_cast<uint32_t*>(loadInfo + 0x6E8);
    if (loadState == 7 && g_program->m_server->m_creationInfo) // ServerLoadState_Done
    {
        KYBER_LOG(Info, "[Server] Level loaded, executing startup commands");

        if (g_program->m_server->m_runningHosted)
        {
            g_program->m_server->OnLevelLoaded();
        }

        for (const auto& command : g_program->m_server->m_creationInfo->loadCommands)
        {
            g_program->m_console->EnqueueCommand(command.c_str());
        }

        g_program->m_server->m_creationInfo->loadCommands.clear();
    }

    return result;
}

bool CheckServerConnectionAlive(ServerConnection* connection)
{
    for (ServerConnection* liveConnection : g_program->m_server->GetServerGameContext()->m_serverPeer->m_connections)
    {
        if (liveConnection == connection)
        {
            return true;
        }
    }

    // if it isn't in peers, then it has been removed elsewhere
    return false;
}

bool ServerConnectionOnCreatePlayerMessageHk(ServerConnection* inst, NetworkCreatePlayerMessage* message)
{
    static const auto trampoline = HookManager::Call(ServerConnectionOnCreatePlayerMessageHk);
    if (!g_program->m_server->m_runningHosted && !g_program->m_isDedicatedServer)
    {
        return trampoline(inst, message);
    }

    if (!g_program->m_server->m_onlineMode)
    {
        Server* server = g_program->m_server;
        std::string playerName = message->playerName != nullptr ? message->playerName : "";
        bool isLocalHost = false;
        bool wrongModeFormat = false;
        std::string presentedPassword;

        // Offline clients present the LAN server password (if any) through
        // the join token: "KyberAuthentication:<password>\n<playerName>".
        // The host joining its own server is marked with "KyberHost:" so it
        // is never treated as a remote player.
        static const std::string hostPrefix = "KyberHost:";
        static const std::string authPrefix = "KyberAuthentication:";
        if (playerName.rfind(hostPrefix, 0) == 0)
        {
            isLocalHost = true;
            playerName = playerName.substr(hostPrefix.size());
        }
        else if (playerName.rfind(authPrefix, 0) == 0)
        {
            std::string rest = playerName.substr(authPrefix.size());
            size_t separator = rest.find('\n');
            if (separator != std::string::npos)
            {
                presentedPassword = rest.substr(0, separator);
                playerName = rest.substr(separator + 1);
            }
            else
            {
                // A client launched in online mode presents an online join
                // token instead of our "<password>\n<name>" format. Its
                // player name cannot be recovered from the token, so fall
                // back to a placeholder instead of an empty name.
                wrongModeFormat = true;
                presentedPassword = rest;
                playerName = "Player-" + rest.substr(0, std::min<size_t>(rest.size(), 8));
            }
        }

        if (!isLocalHost)
        {
            const std::string requiredPassword =
                server->m_creationInfo.has_value() ? server->m_creationInfo->password : "";
            if (!requiredPassword.empty() && presentedPassword != requiredPassword)
            {
                KYBER_LOG(Warning, "[Server] Kicking '" << playerName << "' for invalid LAN server password");
                inst->SafeDisconnect(wrongModeFormat
                                         ? "This is a LAN server. Please join via LAN Play -> JOIN in the launcher."
                                         : "Invalid server password.");
                return false;
            }
        }

        if (!isLocalHost && server->IsLanPlayerBanned(playerName))
        {
            KYBER_LOG(Warning, "[Server] Kicking banned LAN player '" << playerName << "'");
            inst->SafeDisconnect("You are banned from this server.");
            return false;
        }

        message->playerName = StringUtils::CopyWithArena(playerName, FB_SERVER_ARENA);
        KYBER_LOG(Info, "[Server] " << playerName << " joined (Spectator: " << message->isSpectator << ")");
        bool result = trampoline(inst, message);

        ServerPlayer* player = inst->GetPlayer();
        if (player != nullptr)
        {
            const char* safeName = player->m_name != nullptr ? player->m_name : playerName.c_str();
            // Only assign a synthetic ID when the engine gave the player
            // none: overwriting a real online ID breaks end-of-round
            // stats/profile processing on connected clients (the ID is
            // replicated), which crashed LAN clients at every match end.
            if (player->m_onlineId.m_nativeData == 0)
            {
                static uint64_t s_nextLanPlayerId = 1;
                player->m_onlineId.m_nativeData = s_nextLanPlayerId++;
                memset(player->m_onlineId.m_id, 0, sizeof(OnlineId::m_id));
                strncpy(player->m_onlineId.m_id, safeName, sizeof(OnlineId::m_id) - 1);
            }
            KYBER_LOG(Info, "[Server] Player " << safeName << " onlineId=" << player->m_onlineId.m_nativeData);

            server->InitializePlayer(player);
            server->UpdateInfoSnapshot();

            if (g_program->m_scriptManager != nullptr)
            {
                g_program->m_scriptManager->GetEventManager().Fire("ServerPlayer:Joined", player);
            }
        }

        return result;
    }

    // TODO: Read KyberAuthentication join token's payload to print the userId of the player joining
    KYBER_LOG(Info, "[Server] Got player join request (Spectator: " << message->isSpectator << ")");

    std::string playerName = message->playerName;
    static const std::string prefix = "KyberAuthentication:";

    if (playerName.rfind(prefix, 0) != 0)
    {
        KYBER_LOG(Info, "[Server] Kicking " << playerName.c_str() << " as they aren't authenticated");
        inst->SafeDisconnect("KYBER failed to authenticate your connection.\n\nPlease visit discord.gg/kyber for support.");
        return false;
    }

    std::string authToken = playerName.substr(prefix.size());
    NetworkCreatePlayerMessage* copiedMessage = MemoryUtils::Copy(FB_SERVER_ARENA, message);

    g_program->GetAPI()->GetClientServer()->ConsumeJoinToken(g_program->m_server->m_serverId, authToken,
        [inst, playerName, copiedMessage](std::optional<const ConsumeJoinTokenResponse*> response) {
            if (!CheckServerConnectionAlive(inst))
            {
                KYBER_LOG(Warning, "[Server] A player disconnected while their token was getting validated.");
                FB_SERVER_ARENA->free(copiedMessage);
                return;
            }

            if (!response)
            {
                KYBER_LOG(Info, "[Server] Kicking " << playerName.c_str() << " as their join token was invalid");
                inst->SafeDisconnect("KYBER failed to authenticate your connection.\n\nPlease visit discord.gg/kyber for support.");
                return;
            }

            copiedMessage->playerName = (char*)StringUtils::CopyWithArena((*response)->name(), FB_SERVER_ARENA);
            KYBER_LOG(Info, "[Server] Join token processed, letting user join as '" << copiedMessage->playerName << "'");

            uint64_t userId = stoull((*response)->id());

            // we cant inherit this trampoline due to it being static so we have to make a new one
            static const auto trampoline = HookManager::Call(ServerConnectionOnCreatePlayerMessageHk);
            trampoline(inst, copiedMessage);

            ServerPlayer* player = inst->GetPlayer();
            if (player != nullptr)
            {
                player->m_onlineId.m_nativeData = userId;
                memset(player->m_onlineId.m_id, 0, sizeof(OnlineId::m_id));
                strncpy(player->m_onlineId.m_id, player->m_name, sizeof(OnlineId::m_id) - 1);

                g_program->m_server->InitializePlayer(player);

                if (g_program->m_scriptManager != nullptr)
                {
                    g_program->m_scriptManager->GetEventManager().Fire("ServerPlayer:Joined", player);
                }

                g_program->GetAPI()->GetServerManagement()->SendPlayerList();
                g_program->m_server->SendConsoleMessage(StringUtils::Format("%s (%llu) has authenticated and joined the server", player->m_name, userId));

                ServerPlayerAuthenticatedEvent* event = new ServerPlayerAuthenticatedEvent();
                event->connection = inst;
                if ((*response)->has_groupid())
                {
                    event->groupId = (*response)->groupid();
                }
                else
                {
                    event->groupId = 0;
                }

                g_program->m_server->m_eventManager->QueueEvent(event);
            }
            else
            {
                KYBER_LOG(Error, "Failed to run " << copiedMessage->playerName << "'s player initialization stage! Weird behavior WILL happen.");
            }

            FB_SERVER_ARENA->free(copiedMessage->playerName);
            FB_SERVER_ARENA->free(copiedMessage);
        });

    return true;
}

void Server::InitializePlayer(ServerPlayer* player)
{
    if (player == nullptr)
    {
        return;
    }

    OnlineServerPlayerExtent* extent = player->GetOnlineServerPlayerExtent();
    if (extent == nullptr)
    {
        return;
    }

    // Set up inactivity timer
    extent->m_enableInactivityTimer = true;
    extent->m_unusedChatFilterDisabled = false;
}

void Server::Heartbeat(const UpdateParameters& params)
{
    if (!IsRunning() || !m_onlineMode)
    {
        return;
    }

    // Time between heartbeats
    const float kIntervalSeconds = 10;
    static float timer = 0;

    float deltaTime = params.simulationDeltaTime.toSecondsAsFloat();
    timer += deltaTime;

    if (timer < kIntervalSeconds)
    {
        return;
    }

    timer = 0;

    // TODO: Remove and fix SendPlayerList on disconnect
    g_program->GetAPI()->GetServerManagement()->SendPlayerList();

    g_program->GetAPI()->GetServerManagement()->SendKeepAlive();
}

void Server::Register(bool force, bool reuseId)
{
    if (m_lanMode || !IsOnlineMode())
    {
        m_onlineMode = false;
        return;
    }

    if (!force && (!IsRunning() || !m_creationInfo || !m_onlineMode))
    {
        return;
    }

    KYBER_LOG(Info, "[Server] Attempting to register server");

    const std::string previousId = m_serverId;
    std::optional<std::string> response;

    if (reuseId && !previousId.empty())
    {
        response = g_program->GetAPI()->GetServerBrowser()->RegisterServer(m_creationInfo.value(), previousId);
        if (!response)
        {
            KYBER_LOG(Warning, "[Server] Failed to re-register server under id " << previousId << ", registering as a new server");
        }
    }

    if (!response)
    {
        response = g_program->GetAPI()->GetServerBrowser()->RegisterServer(m_creationInfo.value());
    }

    if (!response)
    {
        KYBER_LOG(Error, "[Server] Failed to register server! Retrying...");
        if (!reuseId)
        {
            m_onlineMode = false;
        }
        g_threadExecutor->QueueDelaySecs(GameThread_Server, 0.5, [this, force, reuseId]() { Register(force, reuseId); });
        return;
    }

    m_onlineMode = true;

    m_serverId = response.value();
    UpdateInfoSnapshot();
    KYBER_LOG(Info, "[Server] Registered server successfully, id: " << m_serverId);

    g_program->GetAPI()->GetServerManagement()->Connect(m_serverId);

    if (reuseId && !previousId.empty() && previousId != m_serverId)
    {
        m_socketSpawnInfo = SocketSpawnInfo(false, "", m_serverId, "");

        if (m_socketManager != nullptr && !m_socketManager->m_sockets.empty())
        {
            UDPSocket* socket = m_socketManager->m_sockets.back();
            if (socket != m_natClient)
            {
                socket->ReconnectProxies();
            }
        }
    }
}

void Server::OnEvent(const Event& event)
{
    if (event.is<MainLoopInitStartServerEvent>())
    {
        const auto& e = event.as<MainLoopInitStartServerEvent>();
        m_creationInfo = e.info;
    }
}

void Server::OnSettingsRegistered()
{
}

HookTemplate clientServerHookOffsets[] = {
    { OFFSET_SERVER_CONSTRUCTOR, ServerCtorHk },
    { OFFSET_SERVER_START, ServerStartHk },
    { OFFSET_SERVERPLAYER_SETTEAMID, ServerPlayerSetTeamIdHk },
    { OFFSET_APPLY_SETTINGS, SettingsManagerApplyHk },
    { HOOK_OFFSET(0x1478F8440), PresenceBackendManagerAddBackendHk },
    { HOOK_OFFSET(0x1418CA790), LoadSomethingHk },
    //{ HOOK_OFFSET(0x145FE09E0), ProtoHttpControlHk },
    //{ HOOK_OFFSET(0x145FE1920), ProtoHttpPostHk },
    //{ HOOK_OFFSET(0x145FE2990), ProtoHttpUpdateHk },
    //{ HOOK_OFFSET(0x145FEEA40), ProtoSSLUpdateRecvServerCertHk },
    { HOOK_OFFSET(0x140D4E1D0), MessageStreamAddMessageHk },
    { OFFSET_SERVERCONNECTION_ONCREATEPLAYERMESSAGE, ServerConnectionOnCreatePlayerMessageHk },
    { OFFSET_SERVER_UPDATEPASSPREFRAME, ServerUpdatePassPreFrameHk },
    { OFFSET_SERVERLEVEL_UPDATELOAD, ServerLevelUpdateLoadHk },
    { HOOK_OFFSET(0x140BCF350), ServerLoadLevelMessagePostHk },
    { HOOK_OFFSET(0x14193DA20), ServerSendChatMessageHk },
    { HOOK_OFFSET(0x14843AF70), OnlineServerPlayerExtentUpdateHk },
};

HookTemplate dedicatedServerHookOffsets[] = {
    { OFFSET_SERVER_CONSTRUCTOR, ServerCtorHk },
    { OFFSET_SERVERPLAYER_SETTEAMID, ServerPlayerSetTeamIdHk },
    { HOOK_OFFSET(0x1484213F0), GetSocketManagerHk },
    { HOOK_OFFSET(0x1478F8440), PresenceBackendManagerAddBackendHk },
    { HOOK_OFFSET(0x1418CA790), LoadSomethingHk },
    //{ OFFSET_SERVERCONNECTION_KICKPLAYER, ServerConnectionKickPlayerHk },
    { HOOK_OFFSET(0x140D4E1D0), MessageStreamAddMessageHk },
    { HOOK_OFFSET(0x1418D3380), CreatePresenceBackendHk },
    //{ OFFSET_APPLY_SETTINGS, SettingsManagerApplyHk },
    { OFFSET_SERVERCONNECTION_ONCREATEPLAYERMESSAGE, ServerConnectionOnCreatePlayerMessageHk },
    { OFFSET_SERVER_UPDATEPASSPREFRAME, ServerUpdatePassPreFrameHk },
    { HOOK_OFFSET(0x140BCF350), ServerLoadLevelMessagePostHk },
    { HOOK_OFFSET(0x14193DA20), ServerSendChatMessageHk },
    { HOOK_OFFSET(0x14843AF70), OnlineServerPlayerExtentUpdateHk },
};

void Server::InitializeGameHooks()
{
    if (g_program->m_isDedicatedServer)
    {
        for (HookTemplate& hook : dedicatedServerHookOffsets)
        {
            HookManager::CreateHook(hook.offset, hook.hook);
        }
    }
    else
    {
        for (HookTemplate& hook : clientServerHookOffsets)
        {
            HookManager::CreateHook(hook.offset, hook.hook);
        }
    }

    if (m_squadManager != nullptr)
    {
        m_squadManager->InitializeHooks();
    }

    ChatFilter::InitializeHooks();

    Hook::ApplyQueuedActions();
    KYBER_LOG(Debug, "[Server] Initialized Server Hooks");
}

void Server::EnableGameHooks()
{
    m_hooksRemoved = false;
    return;

    HookManager::EnableHook(OFFSET_SERVER_CONSTRUCTOR);
    HookManager::EnableHook(OFFSET_SERVER_START);
    // HookManager::EnableHook(OFFSET_CLIENT_CONNECTTOADDRESS);
    // HookManager::EnableHook(OFFSET_APPLY_SETTINGS);
    Hook::ApplyQueuedActions();
}

void Server::DisableGameHooks()
{
    m_hooksRemoved = true;
    return;

    HookManager::DisableHook(OFFSET_SERVER_CONSTRUCTOR);
    HookManager::DisableHook(OFFSET_SERVER_START);
    // HookManager::DisableHook(OFFSET_CLIENT_CONNECTTOADDRESS);
    // HookManager::DisableHook(OFFSET_APPLY_SETTINGS);
    Hook::ApplyQueuedActions();
}

void Server::InitializeGamePatches()
{
    BYTE dataPatch[] = { 0xEB };
    MemoryUtils::Patch(HOOK_OFFSET(0x1454DCC9D), (void*)dataPatch, sizeof(dataPatch));

    if (g_program->m_isDedicatedServer)
    {
        MemoryUtils::Nop(HOOK_OFFSET(0x146860582), 3);
        MemoryUtils::Nop(HOOK_OFFSET(0x1418E3F3C), 16);
        MemoryUtils::Nop(HOOK_OFFSET(0x1453B2163), 3);

        BYTE ptch[] = { 0xE9, 0xEF, 0x00 };
        MemoryUtils::Patch(HOOK_OFFSET(0x14183D533), (void*)ptch, sizeof(ptch));
        MemoryUtils::Patch(HOOK_OFFSET(0x140249606), (void*)dataPatch, sizeof(dataPatch));
        return;
    }

    BYTE ptch[] = { 0xB9, 0x01, 0x00, 0x00, 0x00 };
    MemoryUtils::Patch((void*)OFFSET_SERVER_PATCH, (void*)ptch, sizeof(ptch));
    BYTE ptch2[] = { 0x90, 0x90 };
    MemoryUtils::Patch((void*)(OFFSET_SERVER_PATCH + 0x5), (void*)ptch2, sizeof(ptch2));
}

void Server::InitializeChatFilterPreset()
{
    g_program->GetAPI()->GetClientServer()->GetChatFilter([this](std::optional<const ChatFilterResponse*> response) {
        if (!response)
        {
            KYBER_LOG(Error, "[Server] Failed to get preset chat filter list!");
            return;
        }

        MutexGuard<ChatFilter> chatFilter = m_chatFilter.Lock();
        for (const auto& phrase : (*response)->phrases())
        {
            chatFilter->AddBlockedPhrase(phrase.c_str());
        }

        KYBER_LOG(Info, "[Server] Initialized chat filter preset");
    });
}

void Server::InitializeGameSettings()
{
    // WSGameSettings* wsSettings = Settings<WSGameSettings>("Whiteshark");
    // wsSettings->AutoBalanceTeamsOnNeutral = true;

    // AutoPlayerSettings* aiSettings = Settings<AutoPlayerSettings>("AutoPlayers");
    // aiSettings->AllowSuicide = false;

    // Testing chat filter
    //MutexGuard<ChatFilter> chatFilter = m_chatFilter.Lock();
    //chatFilter->AddBlockedPhrase("badword");
    //chatFilter->AddBlockedPhrase("your mom");
}

void Server::OnClientStartup()
{
    static bool firstStartup = true;
    if (!firstStartup)
    {
        return;
    }

    if (!m_creationInfo)
    {
        return;
    }

    firstStartup = false;
    Start(*m_creationInfo, false);
}

void Server::SendConsoleMessage(const std::string& message)
{
    if (!IsRunning())
    {
        return;
    }

    g_program->GetAPI()->GetServerManagement()->SendConsoleMessage(message);
}

void Server::Stop()
{
    KYBER_LOG(Info, "[Server] Stopping Kyber server...");

    m_runningHosted = false;
    m_levelLoaded = false;
    m_levelCompleting = false;
    m_playerManager = nullptr;
    m_serverInstance = nullptr;

    m_serverId.clear();
    m_currentLevel.clear();
    m_currentMode.clear();
    ClearLanBans();
    {
        MutexGuard<LoadLevelRequest> requestGuard = m_latestLoadLevelRequest.Lock();
        requestGuard->level.clear();
        requestGuard->mode.clear();
    }
    m_lanMode = !IsOnlineMode();
    m_onlineMode = IsOnlineMode();
    UpdateInfoSnapshot();

    if (m_socketManager != nullptr && !m_socketManager->m_sockets.empty())
    {
        UDPSocket* socket = m_socketManager->m_sockets.back();
        if (socket != nullptr && socket != m_natClient)
        {
            m_socketManager->Close(socket);
            socket->Close();
        }
    }
}

void Server::UpdateInfoSnapshot()
{
    ServerInfoSnapshot snapshot;
    snapshot.running = IsRunning() && m_serverInstance != nullptr;
    if (snapshot.running)
    {
        snapshot.id = m_serverId;
        snapshot.level = m_currentLevel;
        snapshot.mode = m_currentMode;
        snapshot.mapRotationIndex = m_mapRotation.GetCurrentPlayingIndex();

        if (m_playerManager != nullptr)
        {
            for (ServerPlayer* player : m_playerManager->m_players)
            {
                if (player == nullptr || player->IsAIPlayer())
                {
                    continue;
                }

                ServerPlayerSnapshot playerSnapshot;
                playerSnapshot.id = player->m_onlineId.m_nativeData;
                playerSnapshot.name = player->m_name != nullptr ? player->m_name : "";
                playerSnapshot.teamId = player->m_teamId;
                snapshot.players.push_back(std::move(playerSnapshot));
            }
        }
    }

    std::lock_guard<std::mutex> lock(m_snapshotMutex);
    m_infoSnapshot = std::move(snapshot);
}

ServerInfoSnapshot Server::GetInfoSnapshot() const
{
    std::lock_guard<std::mutex> lock(m_snapshotMutex);
    return m_infoSnapshot;
}

bool Server::IsLocalHostPlayer(const ServerPlayer* player) const
{
    if (player == nullptr || player->m_name == nullptr || g_program == nullptr || g_program->m_isDedicatedServer)
    {
        return false;
    }

    ClientGameContext* clientContext = ClientGameContext::Get();
    if (clientContext == nullptr || clientContext->GetPlayerManager() == nullptr)
    {
        return false;
    }

    ClientPlayer* clientPlayer = clientContext->GetPlayerManager()->GetLocalPlayer(LocalPlayerId_0);
    return clientPlayer != nullptr && clientPlayer->m_name != nullptr && strcmp(clientPlayer->m_name, player->m_name) == 0;
}

void Server::AddLanBan(const std::string& playerName)
{
    if (playerName.empty())
    {
        return;
    }

    std::lock_guard<std::mutex> lock(m_bannedLanPlayerNamesMutex);
    if (std::find(m_bannedLanPlayerNames.begin(), m_bannedLanPlayerNames.end(), playerName) == m_bannedLanPlayerNames.end())
    {
        m_bannedLanPlayerNames.push_back(playerName);
    }
}

bool Server::IsLanPlayerBanned(const std::string& playerName) const
{
    std::lock_guard<std::mutex> lock(m_bannedLanPlayerNamesMutex);
    return std::find(m_bannedLanPlayerNames.begin(), m_bannedLanPlayerNames.end(), playerName) != m_bannedLanPlayerNames.end();
}

void Server::ClearLanBans()
{
    std::lock_guard<std::mutex> lock(m_bannedLanPlayerNamesMutex);
    m_bannedLanPlayerNames.clear();
}
} // namespace Kyber
