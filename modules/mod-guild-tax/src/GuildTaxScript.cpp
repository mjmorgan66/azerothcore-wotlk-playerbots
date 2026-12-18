/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>
 *
 * Taxes copper looted from corpses into the recipient's guild bank.
 * Vendor sales and every other gold source are left alone.
 */

#include "Config.h"
#include "Guild.h"
#include "Log.h"
#include "LootMgr.h"
#include "LootScript.h"
#include "Player.h"
#include "PlayerScript.h"
#include "ScriptMgr.h"
#include "WorldScript.h"
#include <utility>
#include <vector>

namespace
{
    // Set only while HandleLootMoneyOpcode is paying out a corpse.
    // Group members are credited on this same thread before OnLootMoney.
    thread_local bool s_corpseCoinLoot = false;

    // Player pointer is valid for the rest of that loot call.
    thread_local std::vector<std::pair<Player*, uint32>> s_pendingTax;

    uint32 ReadPercent(char const* key, uint32 fallback)
    {
        uint32 value = sConfigMgr->GetOption<uint32>(key, fallback);
        if (value > 100)
            return 100;

        return value;
    }

    // GuildTax.Enabled is the current switch. GuildTax.Enable is the
    // name from the first version of this module. Either one set to 0
    // turns the tax off. A missing key stays enabled.
    bool IsModuleEnabled()
    {
        if (sConfigMgr->GetOption<uint32>("GuildTax.Enabled", 1) == 0)
            return false;

        return sConfigMgr->GetOption<uint32>("GuildTax.Enable", 1) != 0;
    }

    uint32 LootTaxPercent()
    {
        uint32 legacy = sConfigMgr->GetOption<uint32>("GuildTax.TaxLoot", 5);
        return ReadPercent("GuildTax.LootPercent", legacy);
    }

    // Creature corpses use LOOT_CORPSE. Player insignia is stored as
    // skinning after the client loot-type rewrite. Chests and item
    // containers also use LOOT_CORPSE, so the source guid decides.
    bool IsCorpseCoinLoot(Player* player, Loot* loot)
    {
        if (!player || !loot || loot->gold == 0)
            return false;

        ObjectGuid guid = player->GetLootGUID();
        if (guid.IsEmpty())
            guid = loot->sourceWorldObjectGUID;

        if (guid.IsCreatureOrVehicle() && loot->loot_type == LOOT_CORPSE)
            return true;

        if (guid.IsCorpse())
            return true;

        return false;
    }

    // Same room check Player::ModifyMoney uses before it accepts gold.
    bool CanReceiveMoney(Player* player, int32 amount)
    {
        if (amount <= 0)
            return false;

        return player->GetMoney() < uint32(MAX_MONEY_AMOUNT - amount);
    }

    uint32 TaxShare(uint32 money, uint32 percent)
    {
        if (percent == 0 || money == 0)
            return 0;

        uint32 tax = uint32((uint64(money) * percent) / 100);
        if (tax > money)
            tax = money;

        return tax;
    }
}

class GuildTaxSettings
{
public:
    static GuildTaxSettings* instance()
    {
        static GuildTaxSettings settings;
        return &settings;
    }

    void Load()
    {
        percent = LootTaxPercent();
        LOG_INFO("module",
            "GuildTax: corpse loot tax is {}%", percent);
    }

    uint32 percent = 5;
};

#define sGuildTax GuildTaxSettings::instance()

class GuildTax_PlayerScript : public PlayerScript
{
public:
    GuildTax_PlayerScript() : PlayerScript("GuildTax_PlayerScript",
        { PLAYERHOOK_ON_BEFORE_LOOT_MONEY, PLAYERHOOK_ON_MONEY_CHANGED })
    {
    }

    void OnPlayerBeforeLootMoney(Player* player, Loot* loot) override
    {
        // A new loot payout starts clean, even if a previous one aborted.
        s_pendingTax.clear();
        s_corpseCoinLoot = IsCorpseCoinLoot(player, loot);
    }

    void OnPlayerMoneyChanged(Player* player, int32& amount) override
    {
        // Vendor sales, quests, mail, and trades never set the flag.
        if (!s_corpseCoinLoot || !player || amount <= 0)
            return;

        if (!player->GetGuild())
            return;

        if (!CanReceiveMoney(player, amount))
            return;

        uint32 tax = TaxShare(uint32(amount), sGuildTax->percent);
        if (tax == 0)
            return;

        // Remember the share. The guild deposit happens after this
        // credit, so the player actually holds the copper first.
        s_pendingTax.emplace_back(player, tax);
    }
};

class GuildTax_LootScript : public LootScript
{
public:
    GuildTax_LootScript() : LootScript("GuildTax_LootScript",
        { LOOTHOOK_ON_LOOT_MONEY })
    {
    }

    void OnLootMoney(Player* /*player*/, uint32 /*gold*/) override
    {
        // Drop the flag before depositing. The deposit debits the
        // player and must not be treated as another corpse payout.
        s_corpseCoinLoot = false;

        std::vector<std::pair<Player*, uint32>> pending;
        pending.swap(s_pendingTax);

        for (auto const& entry : pending)
        {
            Player* player = entry.first;
            uint32 tax = entry.second;
            if (!player || !player->GetSession() || tax == 0)
                continue;

            Guild* guild = player->GetGuild();
            if (!guild)
                continue;

            if (player->GetMoney() < tax)
                continue;

            if (guild->GetTotalBankMoney() > GUILD_BANK_MONEY_LIMIT - tax)
                continue;

            guild->HandleMemberDepositMoney(player->GetSession(), tax);
            LOG_DEBUG("module",
                "GuildTax: deposited {} copper from {} into {}",
                tax, player->GetName(), guild->GetName());
        }
    }
};

class GuildTax_WorldScript : public WorldScript
{
public:
    GuildTax_WorldScript() : WorldScript("GuildTax_WorldScript",
        { WORLDHOOK_ON_STARTUP })
    {
    }

    void OnStartup() override
    {
        sGuildTax->Load();
    }
};

void AddGuildTaxScripts()
{
    if (!IsModuleEnabled())
    {
        LOG_INFO("module", "GuildTax: disabled");
        return;
    }

    new GuildTax_WorldScript();
    new GuildTax_PlayerScript();
    new GuildTax_LootScript();
}
