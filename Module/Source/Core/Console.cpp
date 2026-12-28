// Copyright Armchair Developers / Sean Kahler. Licensed under GPLv3.

#include <cstddef>
#include <cstdint>
#include <cstring>
#define _WINSOCKAPI_
#include <Core/Console.h>

#include <Hook/HookManager.h>
#include <Base/Log.h>
#include <Utilities/StringUtils.h>
#include <SDK/TypeInfo.h>
#include <Core/Program.h>
#include <Utilities/MemoryUtils.h>
#include <Utilities/PlatformUtils.h>
#include <SDK/Funcs.h>
#include <Network/StreamManager.h>

#include <EASTL/fixed_map.h>

#include <algorithm>
#include <iostream>

using namespace fastdelegate;

namespace Kyber
{
// https://stackoverflow.com/a/13842612
#define SINGLE_ARG(...) __VA_ARGS__

TL_DECLARE_FUNC(0x145478280, void*, AllocatingBuffer_writeEx, void* inst, const void* source, uint64_t size);
TL_DECLARE_FUNC(0x1401B4EB0, void, ConsoleRegistry_registerConsoleMethods, const char* groupName, ConsoleMethod* methods, int count);
TL_DECLARE_FUNC(0x1453ECF10, SINGLE_ARG(eastl::fixed_vector<InstanceMethod, 128>&), ConsoleRegistry_getInstanceMethods);
TL_DECLARE_FUNC(0x14BEC6FE0, void*, NetworkSettingsMessage_ctor, void* inst);
TL_DECLARE_FUNC(0x141BCE400, void, ServerPlayerCustomizationExtent_setActiveKit, ServerPlayerExtent* inst, uint32_t gpId, uint32_t unk0,
    uint32_t vurId, uint32_t skinInfoId);
TL_DECLARE_FUNC(0x141BCFC40, void, ServerPlayerCustomizationExtent_updateActiveKit, ServerPlayerExtent* inst, uint32_t gpId, void** selectionInfo, __int64 garbage);
TL_DECLARE_FUNC(0x14D8987B0, void, PlayerAbilityPickedUpMessage_ctor, PlayerAbilityPickedUpMessage* inst, LocalPlayerId localPlayerId);

void ConsoleContext::pushOutput(const std::string& out)
{
    AllocatingBuffer_writeEx(this, out.c_str(), out.size());
}

void ConsoleRegistry_registerInstanceMethod(FastDelegate1<ConsoleContext&, void>& method, const char* name, const char* groupName)
{
    for (InstanceMethod& m : ConsoleRegistry_getInstanceMethods())
    {
        if (strcmp(m.name, name) == 0)
        {
            m.func = method;
            return;
        }
    }

    InstanceMethod& m = ConsoleRegistry_getInstanceMethods().push_back();
    m.description = "";
    m.func = method;
    m.groupName = StringUtils::CopyWithArena(groupName);
    m.name = StringUtils::CopyWithArena(name);
}

void RestartCommand(ConsoleContext& cc)
{
    if (g_program == nullptr || g_program->m_server == nullptr || !g_program->m_server->IsRunning() ||
        g_program->m_server->m_serverInstance == nullptr)
    {
        cc << "This is a server command, and you aren't running a server!";
        return;
    }

    if (!g_program->m_server->m_levelLoaded)
    {
        KYBER_LOG(Warning, "[Console] Ignoring Restart while level is still loading");
        cc << "Level is still loading; please wait before skipping";
        return;
    }

    if (g_program->m_server->m_levelCompleting.exchange(true))
    {
        KYBER_LOG(Info, "[Console] Level completion is already in progress");
        cc << "Level transition is already in progress";
        return;
    }

    Server_setCompleted();
}

void KickPlayerCommand(ConsoleContext& cc)
{
    if (g_program == nullptr || g_program->m_server == nullptr || !g_program->m_server->IsRunning() ||
        g_program->m_server->m_playerManager == nullptr)
    {
        cc << "This is a server command, and you aren't running a server!";
        return;
    }

    std::istringstream stream(cc.rawArguments != nullptr ? cc.rawArguments : "");
    uint64_t id = 0;
    if (!(stream >> id))
    {
        cc << "Usage: Kyber.KickPlayer <playerId> [reason]";
        return;
    }

    std::string reason;
    std::getline(stream, reason);
    while (!reason.empty() && reason.front() == ' ')
    {
        reason.erase(reason.begin());
    }
    if (reason.empty())
    {
        reason = "Kicked by host";
    }

    ServerPlayer* player = g_program->m_server->m_playerManager->GetPlayerOrSpectator(id);
    if (player == nullptr)
    {
        cc << "Couldn't find player " << id;
        return;
    }

    if (g_program->m_server->IsLocalHostPlayer(player))
    {
        cc << "Cannot kick the local host";
        return;
    }

    std::string playerName = player->m_name != nullptr ? player->m_name : "Unknown";
    g_program->m_server->KickPlayer(player, reason.c_str());
    cc << "Kicked " << playerName << " (" << id << ")";
}

void BanPlayerCommand(ConsoleContext& cc)
{
    if (g_program == nullptr || g_program->m_server == nullptr || !g_program->m_server->IsRunning() ||
        g_program->m_server->m_playerManager == nullptr)
    {
        cc << "This is a server command, and you aren't running a server!";
        return;
    }

    std::istringstream stream(cc.rawArguments != nullptr ? cc.rawArguments : "");
    uint64_t id = 0;
    if (!(stream >> id))
    {
        cc << "Usage: Kyber.BanPlayer <playerId> [reason]";
        return;
    }

    std::string reason;
    std::getline(stream, reason);
    while (!reason.empty() && reason.front() == ' ')
    {
        reason.erase(reason.begin());
    }
    if (reason.empty())
    {
        reason = "Banned by host";
    }

    ServerPlayer* player = g_program->m_server->m_playerManager->GetPlayerOrSpectator(id);
    if (player == nullptr)
    {
        cc << "Couldn't find player " << id;
        return;
    }

    if (g_program->m_server->IsLocalHostPlayer(player))
    {
        cc << "Cannot ban the local host";
        return;
    }

    // Offline there are no online accounts to ban by ID, so bans are kept
    // by player name for the duration of the server session.
    std::string playerName = player->m_name != nullptr ? player->m_name : "";
    g_program->m_server->AddLanBan(playerName);

    g_program->m_server->KickPlayer(player, reason.c_str());
    cc << "Banned " << (playerName.empty() ? "Unknown" : playerName) << " (" << id << ") for this server session";
}

void LoadLevelCommand(ConsoleContext& cc)
{
    if (g_program == nullptr || g_program->m_server == nullptr || !g_program->m_server->IsRunning() ||
        g_program->m_server->m_serverInstance == nullptr)
    {
        cc << "This is a server command, and you aren't running a server!";
        return;
    }

    auto stream = cc.stream();
    std::string level;
    std::string mode;
    stream >> level >> mode;

    if (level.empty() || mode.empty())
    {
        cc << "Usage: Kyber.LoadLevel <level> <mode>";
        return;
    }

    g_program->m_server->LoadNextLevel(level.c_str(), mode.c_str());
}

void LoadSPLevelCommand(ConsoleContext& cc)
{
    auto stream = cc.stream();
    std::string level;
    std::string startPoint;
    std::string initialSubLevel;
    stream >> level >> startPoint >> initialSubLevel;

    g_program->m_server->LoadNextLevel(level.c_str(), "Campaign", startPoint.c_str(), initialSubLevel.c_str());
}

void LoadSPLevel2Command(ConsoleContext& cc)
{
    g_program->m_server->LoadNextLevel(
        "Levels/SP/RootLevel/RootLevel", "Campaign", "S0700_GP_CP02_Escape", "Levels/SP/A2/M2BES/DS02/A2_M2BES_DS02");
}

void AddLevelCommand(ConsoleContext& cc)
{
    auto stream = cc.stream();
    std::string level;
    std::string mode;
    stream >> level >> mode;

    g_program->m_server->m_mapRotation.AddEntry(level.c_str(), mode.c_str());
    KYBER_LOG(Info, "Added " << level << ":" << mode << " to the map rotation");
}

Message* SendStatProgressMessageCtorHk(void* inst, __int64 category, __int64 type, __int64 localPlayerId)
{
    static auto trampoline = HookManager::Call(SendStatProgressMessageCtorHk);
    return trampoline(inst, category, type, localPlayerId);
}

eastl::string ConsoleRegistryExecuteConsoleCommandHk(const char* cmdString, bool force)
{
    static auto trampoline = HookManager::Call(ConsoleRegistryExecuteConsoleCommandHk);

    if (strcmp(cmdString, "ingame|clear") == 0)
    {
        return "clear";
    }

    return trampoline(cmdString, force);
}

// this code is utterly horrific and has no need being such,
// it makes a SendStatProgressMessage that is 0x38 in size and then sets its vtable to whatever that is
void SendStatsCommand(ConsoleContext& cc)
{
    KYBER_LOG(Info, "Dispatching message");
    void* messageManager = g_program->m_server->GetServerGameContext()->m_messageManager;
    __int64 test[7];
    SendStatProgressMessageCtorHk(test, 0x7C89B9B7, 0x933E652C, 0xFF);
    *test = (__int64)0x1431E06F0;
    MessageManagerDispatchMessageHk(messageManager, (Message*)test);
    KYBER_LOG(Info, "Dispatched message");
}

void ServerPlayerExtentDebugCommand(ConsoleContext& cc)
{
    if (!g_program->m_server->IsRunning())
    {
        cc << "This is a server command, and you aren't running a server!";
        return;
    }

    ServerPlayer* player = g_program->m_server->m_playerManager->m_players[0];
    KYBER_LOG(Info, "----- Server Player Extents -----");

    PlayerExtentRegistration* extentRegistration = *reinterpret_cast<PlayerExtentRegistration**>(0x143ED3378);
    while (extentRegistration)
    {
        void* extent = reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(player) + extentRegistration->size);
        KYBER_LOG(Info, "Extent: " << std::hex << extent << " : " << extentRegistration->typeName << " Offset: " << std::hex
                                   << extentRegistration->offset << " Size: " << std::hex << extentRegistration->size);

        extentRegistration = extentRegistration->next;
    }
}

void ClientPlayerExtentDebugCommand(ConsoleContext& cc)
{
    if (g_program->m_isDedicatedServer) 
    {
        cc << "Cant run on non client";
        return;
    }

    ClientPlayer* player = ClientGameContext::Get()->m_clientPlayerManager->GetLocalPlayer(LocalPlayerId_0);
    KYBER_LOG(Info, "----- Client Player Extents -----");

    PlayerExtentRegistration* extentRegistration = *reinterpret_cast<PlayerExtentRegistration**>(0x143EE7850);
    while (extentRegistration)
    {
        ServerPlayerExtent* extent = reinterpret_cast<ServerPlayerExtent*>(reinterpret_cast<uintptr_t>(player) + extentRegistration->size);
        KYBER_LOG(Info, "Extent: " << std::hex << extent << " : " << extentRegistration->typeName << " Offset: " << std::hex
                                   << extentRegistration->offset << " Size: " << std::hex << extentRegistration->size);

        extentRegistration = extentRegistration->next;
    }
}

void DebugServerPlayerManagerAddressCommand(ConsoleContext& cc)
{
    KYBER_LOG(Info, "Player Manager: " << std::hex << g_program->m_server->m_playerManager);
}

void TestSetPlayerActiveKit(ConsoleContext& cc)
{
    auto stream = cc.stream();
    std::string playerName;
    int gp;
    int maxCount;
    int vurId;
    int skinInfo;
    stream >> playerName >> gp >> maxCount >> vurId >> skinInfo;

    cc << "Done";
}

void TestUpdateActiveKit(ConsoleContext& cc)
{
    auto stream = cc.stream();
    std::string playerName;
    uint32_t gp;
    stream >> playerName >> gp;

    ServerPlayer* serverPlayer = g_program->m_server->m_playerManager->GetPlayer(playerName.c_str());
    ServerPlayerExtent* extent = serverPlayer->GetServerPlayerCustomizationExtent();

    __int64 data1[6];
    __int64 data2[1];
    void* data1Ptr = &data1[1];
    void* data2Ptr = &data2[0];

    Asset* assets1[3];
    assets1[0] = reinterpret_cast<Asset*>(ResourceManagerLookupDataContainer("Gameplay/Equipment/Abilities/Ability_BattleCommand/SC_Trooper_37"));

    // ServerPlayerCustomizationExtent_updateActiveKit(extent, gp, (void**)0x142D6CDE0, (void**)0x142D6CDE0);
    ServerPlayerCustomizationExtent_updateActiveKit(extent, 1605240203, reinterpret_cast<void**>(&assets1), (__int64)0x142D6CDE0);
    cc << "Done";
}

void TestSetAbility(ConsoleContext& cc)
{
    auto stream = cc.stream();
    std::string playerName;
    uint32_t abilityId;
    uint32_t slot;
    stream >> playerName >> abilityId >> slot;

    ServerPlayer* serverPlayer = g_program->m_server->m_playerManager->GetPlayer(playerName.c_str());

    PlayerAbilityPickedUpMessage* message = (PlayerAbilityPickedUpMessage*)FB_SERVER_ARENA->alloc(sizeof(PlayerAbilityPickedUpMessage));
    PlayerAbilityPickedUpMessage_ctor(message, serverPlayer->m_localPlayerId);

    message->playerId = serverPlayer->m_onlineId.m_nativeData;
    message->abilityId = abilityId;
    message->playerAbilityCategory = slot;

    g_program->m_server->GetServerGameContext()->m_serverPeer->SendMessage(message);
    g_program->m_server->GetServerGameContext()->m_messageManager->QueueMessage(reinterpret_cast<Message*>(message), 0.0f);

    cc << "Done";
}

void DebugLogComponentsInCharacter(ConsoleContext& cc)
{
    if (!g_program->m_server->IsRunning())
    {
        cc << "This is a server command, and you aren't running a server!";
        return;
    }

    ServerPlayer* player = g_program->m_server->m_playerManager->m_players[0];
    if (player == nullptr)
    {
        return;
    }

    ServerCharacterEntity* character;
    if ((character = player->GetCharacterEntity()) == nullptr)
    {
        return;
    }
    KYBER_LOG(Info, "----- Character Components List Begin -----");

    const ComponentContainer& components = *character->m_componentContainer;
    for (ComponentContainer::Iterator componentIt = components.begin(); componentIt != components.end(); componentIt++)
    {
        if (componentIt == nullptr || componentIt->m_component == nullptr)
        {
            continue;
        }
        KYBER_LOG(Info, std::hex << componentIt->m_component << " " << componentIt->m_component->getType()->getName());
    }

    KYBER_LOG(Info, "----- Character Components List End -----");
}

void LogMemoryLeakCommand(ConsoleContext& cc)
{
    cc << "Memory leaked: " << MemoryLeakDb::GetTotalLeaked() << " bytes";
}

void SaveLocationCommand(ConsoleContext& cc)
{
    // ClientCharacterEntity* entity = ClientGameContext::Get()->GetPlayerManager()->GetLocalPlayer()->controlledControllable;

    ClientCharacterEntity* entity = nullptr;
    if (entity == nullptr)
    {
        return;
    }

    Vec3 location = entity->m_clientSoldierPrediction->Location;
    KYBER_LOG(Info, "Player X: " << location.x << " Y: " << location.y << " Z: " << location.z);

    std::ofstream outfile;

    outfile.open("PlayerLocations.txt", std::ios_base::app | std::ios_base::app); // append instead of overwrite
    outfile << location.x << "," << location.y << "," << location.z;
    outfile << std::endl;
}

void CrashGameCommand(ConsoleContext& cc)
{
    int* ptr = nullptr;
    *ptr = 1;
}

void SetTeamCommand(ConsoleContext& cc)
{
    if (g_program == nullptr || g_program->m_server == nullptr || !g_program->m_server->IsRunning() ||
        g_program->m_server->m_playerManager == nullptr)
    {
        cc << "This is a server command, and you aren't running a server!";
        return;
    }

    std::istringstream stream(cc.rawArguments != nullptr ? cc.rawArguments : "");
    std::string playerName;
    int team = 0;
    if (!(stream >> playerName >> team))
    {
        cc << "Usage: Kyber.SetTeam <player> <team>";
        return;
    }

    ServerPlayer* player = g_program->m_server->m_playerManager->GetPlayer(playerName.c_str());
    if (player == nullptr)
    {
        cc << "Couldn't find player " << playerName;
        return;
    }

    player->SetTeam(team);
    cc << "Set " << playerName << " to team " << team;
}

void SetTeamByIndexCommand(ConsoleContext& cc)
{
    if (g_program == nullptr || g_program->m_server == nullptr || !g_program->m_server->IsRunning() ||
        g_program->m_server->m_playerManager == nullptr)
    {
        cc << "This is a server command, and you aren't running a server!";
        return;
    }

    std::istringstream stream(cc.rawArguments != nullptr ? cc.rawArguments : "");
    int index = -1;
    int team = 0;
    if (!(stream >> index >> team))
    {
        cc << "Usage: Kyber.SetTeamByIndex <playerIndex> <team>";
        return;
    }

    auto& players = g_program->m_server->m_playerManager->m_players;
    if (index < 0 || players.size() <= static_cast<size_t>(index))
    {
        cc << "Player index out of bounds";
        return;
    }

    ServerPlayer* player = players[index];
    if (player == nullptr)
    {
        cc << "Couldn't find player at " << index;
        return;
    }

    player->SetTeam(team);
    cc << "Set " << (player->m_name != nullptr ? player->m_name : "Unknown") << " to team " << team;
}

void SetTeamByIdCommand(ConsoleContext& cc)
{
    if (g_program == nullptr || g_program->m_server == nullptr || !g_program->m_server->IsRunning() ||
        g_program->m_server->m_playerManager == nullptr)
    {
        cc << "This is a server command, and you aren't running a server!";
        return;
    }

    std::istringstream stream(cc.rawArguments != nullptr ? cc.rawArguments : "");
    uint64_t id = 0;
    int team = 0;
    if (!(stream >> id >> team))
    {
        cc << "Usage: Kyber.SetTeamById <playerId> <team>";
        return;
    }

    ServerPlayer* player = g_program->m_server->m_playerManager->GetPlayer(id);
    if (player == nullptr)
    {
        cc << "Couldn't find player " << id;
        return;
    }

    player->SetTeam(team);
    cc << "Set " << (player->m_name != nullptr ? player->m_name : "Unknown") << " to team " << team;
}

void FullTeamSwapCommand(ConsoleContext& cc)
{
    if (g_program == nullptr || g_program->m_server == nullptr || !g_program->m_server->IsRunning())
    {
        cc << "This is a server command, and you aren't running a server!";
        return;
    }

    ServerGameContext* gameContext = g_program->m_server->GetServerGameContext();
    if (gameContext == nullptr || gameContext->GetPlayerManager() == nullptr)
    {
        cc << "Server player manager is not available";
        return;
    }

    auto& playerList = gameContext->GetPlayerManager()->m_players;
    for (ServerPlayer* player : playerList)
    {
        if (player == nullptr || player->IsAIPlayer())
        {
            continue;
        }
        player->SetTeam(player->m_teamId != 1 ? 1 : 2);
    }

    cc << "Successfully swapped both teams to the opposite side";
}

void ShuffleTeamsCommand(ConsoleContext& cc)
{
    if (g_program == nullptr || g_program->m_server == nullptr || !g_program->m_server->IsRunning())
    {
        cc << "This is a server command, and you aren't running a server!";
        return;
    }

    ServerGameContext* gameContext = g_program->m_server->GetServerGameContext();
    if (gameContext == nullptr || gameContext->GetPlayerManager() == nullptr)
    {
        cc << "Server player manager is not available";
        return;
    }
    
    // Create new vector of purely real players
    eastl::vector<ServerPlayer*> players;
    players.reserve(64);

    auto& playerList = gameContext->GetPlayerManager()->m_players;
    for (ServerPlayer* player : playerList)
    {
        if (player == nullptr || player->IsAIPlayer())
        {
            continue;
        }

        players.push_back(player);
    }

    const size_t totalPlayerCount = players.size();

    if (!totalPlayerCount)
    {
        return;
    }

    // Randomize list with Fisher-Yates shuffle
    for (int i = totalPlayerCount - 1; i >= 0; i--)
    {
        int j = rand() % (i + 1);
        eastl::swap(players[i], players[j]);
    }

    // Group players by their squads
    eastl::vector<eastl::vector<ServerPlayer*>> groupedPlayers;
    eastl::unordered_map<uint64_t, size_t> groupIdToGroupIndex; // index into list above for groups that exist
    groupedPlayers.reserve(totalPlayerCount);

    bool partyExists = false;
    for (ServerPlayer* player : players)
    {
        uint64_t playerGroupId = g_program->m_server->m_squadManager->FindPlayerGroup(player);
        if (playerGroupId != 0)
        {
            const auto& it = groupIdToGroupIndex.find(playerGroupId);
            if (it != groupIdToGroupIndex.end())
            {
                auto& groupPlayerList = groupedPlayers[it->second];
                groupPlayerList.push_back(player);
            }
            else
            {
                groupIdToGroupIndex[playerGroupId] = groupedPlayers.size();
                eastl::vector<ServerPlayer*> newGroupPlayerList;
                newGroupPlayerList.push_back(player);
                groupedPlayers.push_back(newGroupPlayerList);
                partyExists = true;
            }
        }
        else 
        {
            eastl::vector<ServerPlayer*> soloPlayerList;
            soloPlayerList.push_back(player);
            groupedPlayers.push_back(soloPlayerList);
        }
    }

    if (!partyExists) // All solo players, use simple assignment
    {
        for (int i = 0; i < totalPlayerCount; i++)
        {
            players[i]->SetTeam(i < (totalPlayerCount / 2) ? 2 : 1); // Bias towards assigning to team 1
            KYBER_LOG(Debug, "Player " << players[i]->m_name << " set to team " << players[i]->m_teamId);
        }
    }
    else // Somewhere there is a group so we will 
    {
        size_t assignedPlayerCount = 0;
        size_t team1Count = 0;
        size_t team2Count = 0;

        while (assignedPlayerCount < totalPlayerCount)
        {
            // Go through entire list and find the largest group.
            size_t bestCandidate = 0;
            size_t max = 0;
            for (int i = 0; i < groupedPlayers.size(); i++)
            {
                size_t groupSize = groupedPlayers[i].size();
                if (groupSize > max)
                {
                    bestCandidate = i;
                    max = groupSize;
                }
            }

            // Prefer team1
            size_t* teamCountAffected = team1Count > team2Count ? &team2Count : &team1Count;
            TeamId teamToAssign = team1Count > team2Count ? Team2 : Team1;

            const eastl::vector<ServerPlayer*>& groupList = groupedPlayers[bestCandidate];
            for (int i = 0; i < groupList.size(); i++)
            {
                groupList[i]->SetTeam(teamToAssign);
            }

            *teamCountAffected += groupList.size();
            assignedPlayerCount += groupList.size();
            groupedPlayers.erase_unsorted(&groupedPlayers[bestCandidate]);
        }

        KYBER_ASSERT(assignedPlayerCount == team1Count + team2Count);
    }

    cc << "Successfully shuffled teams.";
}

// straight from ChatGPT. std::stof() can raise exceptions if given an invalid input and
// we really want to avoid that.
float StrToFloatOrDefault(std::string_view s, float default_value = 0.0f)
{
    float value;
    auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), value);

    // Must consume entire string and succeed
    if (ec != std::errc{} || ptr != s.data() + s.size())
        return default_value;

    return value;
}

void TeleportCommand(ConsoleContext& cc)
{
    auto stream = cc.stream();
    std::string playerName;
    std::string otherPlayerOrX;
    float y, z = 0.f;
    stream >> playerName >> otherPlayerOrX >> y >> z;

    if (!g_program->m_server->IsRunning())
    {
        cc << "This is a server command, and you aren't running a server!";
        return;
    }

    ServerPlayer* player = g_program->m_server->GetServerGameContext()->GetPlayerManager()->GetPlayer(playerName.c_str());
    if (player == nullptr)
    {
        cc << "Couldn't find player " << playerName;
        return;
    }

    LinearTransform transform;

    ServerPlayer* otherPlayer = g_program->m_server->GetServerGameContext()->GetPlayerManager()->GetPlayer(otherPlayerOrX.c_str());
    if (otherPlayer != nullptr)
    {
        SpatialEntity* otherPlayerEntity;
        if ((otherPlayerEntity = (SpatialEntity*)otherPlayer->GetCharacterEntity()) ||
            (otherPlayerEntity = (SpatialEntity*)otherPlayer->GetVehicleEntity()))
        {
            otherPlayerEntity->GetTransform(transform);
            KYBER_LOG(Info, "Character entity debug: " << otherPlayerEntity->getType()->getName() << std::hex << otherPlayerEntity);
        }
    }
    else 
    {
        transform = LinearTransform(StrToFloatOrDefault(otherPlayerOrX), y, z);
    }

    bool success = player->Teleport(transform);
    if (!success)
    {
        cc << "Failed to teleport " << playerName << ", are they spawned in?";
        return;
    }

    cc << "Teleported " << playerName << " to " << transform.trans.x << "," << transform.trans.y << "," << transform.trans.z;
}

void SetBattlepointsCommand(ConsoleContext& cc)
{
    auto stream = cc.stream();
    std::string playerName;
    int amount;
    stream >> playerName >> amount;

    if (!g_program->m_server->IsRunning())
    {
        cc << "This is a server command, and you aren't running a server!";
        return;
    }

    ServerPlayer* player = g_program->m_server->m_playerManager->GetPlayer(playerName.c_str());
    if (player == nullptr)
    {
        cc << "Couldn't find player " << playerName;
        return;
    }

    player->GetServerPlayerCustomizationExtent()->SetBattlepoints(amount);
    cc << "Set " << playerName << "'s battlepoints to " << amount;
}

void GiveBattlepointsCommand(ConsoleContext& cc)
{
    auto stream = cc.stream();
    std::string playerName;
    int amount;
    stream >> playerName >> amount;

    if (!g_program->m_server->IsRunning())
    {
        cc << "This is a server command, and you aren't running a server!";
        return;
    }

    ServerPlayer* player = g_program->m_server->m_playerManager->GetPlayer(playerName.c_str());
    if (player == nullptr)
    {
        cc << "Couldn't find player " << playerName;
        return;
    }

    player->GetServerPlayerCustomizationExtent()->AddBattlepoints(amount);
    cc << "Gave " << playerName << " " << amount << " battlepoints, now has " << player->GetServerPlayerCustomizationExtent()->m_battlepoints << " total";
}

void BroadcastCommand(ConsoleContext& cc)
{
    if (g_program == nullptr || g_program->m_server == nullptr || !g_program->m_server->IsRunning() ||
        g_program->m_server->m_serverInstance == nullptr || !g_program->m_server->m_levelLoaded)
    {
        cc << "This is a server command, and no level is currently loaded!";
        return;
    }

    g_program->m_server->BroadcastMessage(cc.rawArguments != nullptr ? cc.rawArguments : "", "ADMIN", ChatChannel_Admin);
}

void HotReloadLuaCommand(ConsoleContext& cc)
{
    if (g_program->m_scriptManager == nullptr)
    {
        return;
    }

    auto stream = cc.stream();
    std::string realm;
    stream >> realm;

    PluginRealm pluginRealm;
    if (realm == "client")
    {
        pluginRealm = PluginRealm_Client;
    }
    else if (realm == "server")
    {
        pluginRealm = PluginRealm_Server;
    }
    else
    {
        cc << "Invalid realm. Options: client/server";
        return;
    }

    g_program->m_scriptManager->Reset();
    g_program->m_scriptManager->LoadScripts(pluginRealm);

    cc << "Hot reloaded scripts for realm [" << realm << "].";
}

void JoinServerCommand(ConsoleContext& cc)
{
    auto stream = cc.stream();
    std::string ip;
    uint16_t port;
    stream >> ip >> port;

    cc << "Connecting to " << ip << ":" << port << "...";
    g_program->m_client->JoinServer("", ip, port, "", false);
}

void FullEntityBusInternalFireEventHk2(void* inst, const DataContainer* data, const EntityEvent* entityEvent)
{
    static auto trampoline = HookManager::Call(FullEntityBusInternalFireEventHk2);
    if (data != nullptr && entityEvent != nullptr)
    {
        const Guid* guid = data->GetInstanceGuid();
        std::stringstream a;
        if (guid != nullptr)
        {
            a << " (exported: " << guid->ToString() << ")";
        }
        KYBER_LOG(Info, data->getType()->getName() << a.str() << " is calling event " << std::hex << entityEvent->eventId);
    }
    trampoline(inst, data, entityEvent);
}

void* EntityFactoryInternalCreateEntityHk(void* params, void* dc)
{
    static auto trampoline = HookManager::Call(EntityFactoryInternalCreateEntityHk);
    DataContainer* data = *(DataContainer**)((__int64)params + 0x110);
    const char* name = data->getType()->getName();

    if (g_program->m_entityManager != nullptr)
    {
        TypeObject* entityManagerEntity = g_program->m_entityManager->CreateEntity(params, data);
        if (entityManagerEntity != nullptr)
        {
            return entityManagerEntity;
        }
    }

    void* entity = trampoline(params, dc);

    if (entity != nullptr && g_program->m_entityManager != nullptr)
    {
        g_program->m_entityManager->OnEntityCreated(reinterpret_cast<NativeEntity*>(entity));
    }

    return entity;
}

void RegisterConsoleCommand(StaticConsoleMethodPtr_t func, const char* name, const char* description)
{
    ConsoleMethod* method = new ConsoleMethod{ func, name, 0, description };
    ConsoleRegistry_registerConsoleMethods("Kyber", method, 1);
}

Console::Console()
{
    KYBER_LOG(Info, "[Console] Initializing Console Commands");
    HookManager::CreateHook(HOOK_OFFSET(0x1474DA700), EntityFactoryInternalCreateEntityHk);
    //HookManager::CreateHook(HOOK_OFFSET(0x1473295D0), OnCreateHelperHk);
    //HookManager::CreateHook(HOOK_OFFSET(0x140196CF0), SendStatProgressMessageCtorHk);
    HookManager::CreateHook(HOOK_OFFSET(0x1401A8980), ConsoleRegistryExecuteConsoleCommandHk);
    Hook::ApplyQueuedActions();

    // MemoryUtils::Nop(HOOK_OFFSET(0x14543CFB2), 4);

    BYTE ptch[] = { 0xEB };
    MemoryUtils::Patch(HOOK_OFFSET(0x1401D0D03), (void*)ptch, sizeof(ptch));
    MemoryUtils::Patch(HOOK_OFFSET(0x1401D0D5B), (void*)ptch, sizeof(ptch));

    RegisterConsoleCommand(&RestartCommand, "Restart");
    RegisterConsoleCommand(&KickPlayerCommand, "KickPlayer");
    RegisterConsoleCommand(&BanPlayerCommand, "BanPlayer");
    RegisterConsoleCommand(&LoadLevelCommand, "LoadLevel", "<level> <mode>");
    RegisterConsoleCommand(&LoadSPLevelCommand, "LoadSPLevel", "<level> <startPoint> <initialSubLevel>");
    RegisterConsoleCommand(&LoadSPLevel2Command, "LoadSPLevel2");
    RegisterConsoleCommand(&AddLevelCommand, "AddLevel", "<level> <mode>");
    RegisterConsoleCommand(&SendStatsCommand, "SendStats");
    RegisterConsoleCommand(&ServerPlayerExtentDebugCommand, "ServerPlayerExtentDebug");
    RegisterConsoleCommand(&ClientPlayerExtentDebugCommand, "ClientPlayerExtentDebug");
    RegisterConsoleCommand(&DebugServerPlayerManagerAddressCommand, "PlayerManagerAddr");
    RegisterConsoleCommand(&SaveLocationCommand, "SaveLocation");
    RegisterConsoleCommand(&CrashGameCommand, "CrashGame");
    RegisterConsoleCommand(&SetTeamCommand, "SetTeam", "<player> <team>");
    RegisterConsoleCommand(&SetTeamByIndexCommand, "SetTeamByIndex", "<playerIndex> <team>");
    RegisterConsoleCommand(&SetTeamByIdCommand, "SetTeamById", "<playerId> <team>");
    RegisterConsoleCommand(&FullTeamSwapCommand, "FullTeamSwap");
    RegisterConsoleCommand(&ShuffleTeamsCommand, "ShuffleTeams");
    RegisterConsoleCommand(&TeleportCommand, "Teleport", "<player> <x> <y> <z>");
    RegisterConsoleCommand(&SetBattlepointsCommand, "SetBattlepoints", "<player> <amount>");
    RegisterConsoleCommand(&GiveBattlepointsCommand, "GiveBattlepoints", "<player> <amount>");
    RegisterConsoleCommand(&BroadcastCommand, "Broadcast", "<message>");
    RegisterConsoleCommand(&JoinServerCommand, "JoinServer", "<ip> <port>");
    RegisterConsoleCommand(&HotReloadLuaCommand, "HotReloadLua");
    RegisterConsoleCommand(&TestSetPlayerActiveKit, "TestSetActive", "<player> <gpId> <unknown> <vurId> <skinInfoId>");
    RegisterConsoleCommand(&TestUpdateActiveKit, "TestUpdateActive", "<player> <gpId>");
    RegisterConsoleCommand(&TestSetAbility, "TestSetAbility", "<player> <abilityId> <slot>");
    RegisterConsoleCommand(&DebugLogComponentsInCharacter, "DebugLogComponentsCharacter");
    RegisterConsoleCommand(&LogMemoryLeakCommand, "LogMemoryLeak");

    if (true || !g_program->m_isDedicatedServer)
    {
        return;
    }

    typedef FastDelegate<void(const char*, const char*, uint32_t)> HandlerDelegate_t;
    auto s_outputHandlers = (eastl::vector<HandlerDelegate_t>*)0x143A5B1C0;

    auto delegate = HandlerDelegate_t([](const char* tag, const char* line, uint32_t size) { std::cout << line; });
    s_outputHandlers->push_back(delegate);
}

void Console::UnregisterCommand(const char* name)
{
    eastl::fixed_vector<InstanceMethod, 128>& methods = ConsoleRegistry_getInstanceMethods();
    for (eastl::fixed_vector<InstanceMethod, 128>::iterator it = methods.begin(); it != methods.end();)
    {
        if (strcmp(name, it->name) != 0)
        {
            ++it;
            continue;
        }

        it = methods.erase(it);
        return;
    }
}

void Console::EnqueueCommand(const char* cmd)
{
    auto delegate = fastdelegate::FastDelegate<void(const char*)>([](const char* result) {
        if (strlen(result) == 0)
        {
            return;
        }

        KYBER_LOG(Info, "[Console] " << result);
    });

    KYBER_LOG(Info, "[Console] > " << cmd);
    Console_enqueueCommand(cmd, delegate);
}
} // namespace Kyber
