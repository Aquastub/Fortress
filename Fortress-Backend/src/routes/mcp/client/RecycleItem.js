// Recycles a schematic: the schematic is destroyed and the player gets back
//   - the materials it takes to craft it (its Requirements: wood/stone/metal and the crafting ingredients), and
//   - schematic XP: what it cost to level it up, plus a bonus.
// The client has the button wired to this op and expects the rewards back from it.
const { getItem, getTable } = require("../../../util/gameData");
const ProfileWrapper = require("../../../util/ProfileWrapper");
const XPAccountItemLevels = getTable("XPAccountItemLevels");
const RetireHero = require("./RetireHero");
const { sacrificeXp } = require("../../../util/sacrificeXp");
const starterStriker = require("../../../util/starterStriker");

// A recycled schematic gives back more XP than it took in, so levelling one and binning it is not a loss.
const kBonus = 0.15;
// The share of the crafting materials that comes back (1 = all of it).
const kMaterialRefund = 1;

// The profile template of a crafting requirement, from the class in its ObjectName ("FortIngredientItemDefinition'Ingredient_Nuts_Bolts'").
const kRequirementPrefix = {
    FortResourceItemDefinition: "Resource",
    FortIngredientItemDefinition: "Ingredient",
    FortConsumableItemDefinition: "Food",
};

// Levels start at 1.
function xpToLevel(Row, level) {
    let xp = 0;
    for (let i = 0; i < (level || 1) - 1; i++) {
        xp += Row.Keys[i]?.Value || 0;
    }
    return xp;
}

// What crafting the schematic used up and is given back: [{ templateId, quantity }].
function craftingRefund(itemInfo) {
    const refund = [];
    for (const requirement of itemInfo?.Properties?.Requirements || []) {
        if (requirement.bIsConsumed === false) continue;
        const [className, name] = String(requirement.ItemDefinition?.ObjectName || "").split("'");
        const prefix = kRequirementPrefix[className];
        const templateId = prefix && name && `${prefix}.${name.toLowerCase()}`;
        const quantity = Math.floor((requirement.Count || 0) * kMaterialRefund);
        if (templateId && quantity > 0 && getItem(templateId)) refund.push({ templateId, quantity });
    }
    return refund;
}

// Adds to the stack the account already has, whatever its size (ingredients start at 100000, past the item's own stack
// cap); only an item the account has none of gets a new stack.
function giveBack(profileWrapper, templateId, quantity, changes) {
    const found = profileWrapper.findTemplateId(templateId);
    if (!found) return profileWrapper.addQuantity(templateId, quantity, changes);
    found.value.quantity = (found.value.quantity || 0) + quantity;
    profileWrapper.profile.markModified(`items.${found.key}`);
    changes.push({ changeType: "itemQuantityChanged", itemId: found.key, quantity: found.value.quantity });
}

module.exports = {
    name: "RecycleItem",
    allowedProfiles: ["profile0"],
    handle: async (req, res, profile) => {
        const { targetItemId, quantity = 1 } = req.body || {};
        if (!targetItemId) return res.status(400).json({ error: "missing_target_item_id" });

        const profileWrapper = new ProfileWrapper(profile);
        const targetItem = profile.items[targetItemId];
        if (!targetItem) return res.status(400).json({ error: "invalid_target_item" });
        if (starterStriker.isStriker(targetItem) && starterStriker.protectedId(profile) === targetItemId) {
            return res.status(403).json({ error: "protected_starter_schematic" });
        }
        if (/^(?:schematic|ingredient|trap|gadget)\.(?:outpostupgrade_stormshieldamplifier|trap_floor_track|g_track)$/i.test(targetItem.templateId))
            return res.status(403).json({ error: "protected_mission_item" });
        // The client's Retire button for heroes and survivors is wired to this same op, so a hero or a survivor
        // (worker) is retired here: removed, with its levels paid back as People XP. Refusing it was why survivors
        // could not be retired.
        if (/^(Hero|Worker)\./i.test(targetItem.templateId)) {
            req.body = { ...req.body, heroId: targetItemId };
            return RetireHero.handle(req, res, profile);
        }
        if (/^(Resource|Ingredient)\./i.test(targetItem.templateId)) {
            if (!Number.isSafeInteger(quantity) || quantity < 1 || quantity > targetItem.quantity)
                return res.status(400).json({ error: "invalid_quantity" });
            profileWrapper.removeItemQuantity(targetItemId, quantity, req.mcp.profileChanges);
            await profile.save();
            return;
        }
        if (!/^(Schematic|Trap)\./i.test(targetItem.templateId)) return res.status(400).json({ error: "invalid_target_item" });

        const itemInfo = getItem(targetItem.templateId);
        const gainedXp = sacrificeXp(targetItem.templateId, targetItem.attributes?.level);
        if (gainedXp === null) return res.status(400).json({ error: "invalid_row_name" });
        const granted = [{ templateId: "AccountResource.schematicxp", quantity: gainedXp }, ...craftingRefund(itemInfo)];

        if (starterStriker.isStriker(targetItem)) starterStriker.remember(profile);
        profileWrapper.removeItemQuantity(targetItemId, 1, req.mcp.profileChanges);
        for (const { templateId, quantity } of granted) giveBack(profileWrapper, templateId, quantity, req.mcp.profileChanges);

        await profile.save();

        req.mcp.notifications = [{
            type: "ItemReward",
            primary: true,
            displayLevel: 0,
            overrideTier: 0,
            tier: 0,
            lootGranted: { persistentItems: [], worldItems: [], tierGroupName: targetItem.templateId.split(".")[1] },
        }];
        // Each reward is listed with what was granted by this recycle, not the size of the stack it went into.
        for (const { templateId, quantity } of granted) {
            const found = profileWrapper.findTemplateId(templateId);
            if (found && quantity > 0) req.mcp.notifications[0].lootGranted.persistentItems.push({
                itemGuid: found.key, itemType: templateId, quantity, attributes: found.value.attributes
            });
        }
    }
};
