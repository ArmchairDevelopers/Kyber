#include <Entity/Overrides/ConsoleCommandEntity.h>

#include <Entity/KyberSettings.h>
#include <Core/Program.h>

namespace Kyber
{
static void** g_realmContext = (void**) 0x143FBA4B8;
TL_DECLARE_FUNC(0x1471A19F0, void*, RealmContext_setCurrentContext, void* context);

KB_IMPLEMENT_ENTITY_OVERRIDE(ConsoleCommandEntity, ConsoleCommandEntityData);

ConsoleCommandEntity::ConsoleCommandEntity(EntityManager* entityManager, NativeEntity* entity, ConsoleCommandEntityData* data)
    : KyberEntity(entity, data)
{
    KYBER_LOG(Info, "Created a console command entity");
    // SetWantUpdates(true);
    m_commands = data->Commands;
}

// void ConsoleCommandEntity::Update(const UpdateParameters& params)
// {

// }

void ConsoleCommandEntity::Event(EntityEvent* event)
{
    if (!event->Is("Execute")) {
        return;
    }

    FBArray<const char*> commands = m_commands;
    KYBER_LOG(Debug, "[ConsoleCommandEntity] A console command entity with " << commands.size() << " commands was triggered.");
    if (commands.size() > 0)
    {
        for (const char*& command : commands)
        {
            KYBER_LOG(Debug, "[ConsoleCommandEntity]   " << command);
            g_program->m_console->EnqueueCommand(command);
        }
        // EnqueueCommand has not return value, so *Result outputs are not possible.
        // However, we can emit OnResult.
        FireEvent("OnResult");
    } else
    {
        // Use DynamicCommand instead.
        auto dynCmdField = GetFieldReader<char*>("DynamicCommand");
        std::string dynCmd = dynCmdField.HasConnection() && dynCmdField.HasConnectionValue() ? dynCmdField.Get() : GetData()->DynamicCommand;
        KYBER_LOG(Debug, "[ConsoleCommandEntity]   Executing dynamic command: " << dynCmd);
        g_program->m_console->EnqueueCommand(dynCmd.c_str());
    }
}

} // namespace Kyber