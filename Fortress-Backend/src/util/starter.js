// Starter extras every account should have: the ammo crafting schematics.
// Without them the Craft menu has no ammo recipes, so ammo could never be made.
const ProfileWrapper = require("./ProfileWrapper");
const { getItem, generateAttributes } = require("./gameData");

const kAmmoSchematics = [
    "Schematic.ammo_bulletslight",
    "Schematic.ammo_bulletsmedium",
    "Schematic.ammo_bulletsheavy",
    "Schematic.ammo_shells",
    "Schematic.ammo_energycell",
];

// Original OT6.5 recipes. The assignment to the starter collection is a restoration choice;
// the recipe definitions, results, ingredient counts and use times are from the supplied data.
const kStarterSchematics = [...kAmmoSchematics,
    "Schematic.ingredient_duct_tape", "Schematic.ingredient_gunpowder", "Schematic.ingredient_mechanical_parts",
    "Schematic.consumable_recovery_balm", "Schematic.consumable_recovery_bandage",
    "Schematic.consumable_recovery_firstaidkit", "Schematic.consumable_recovery_healthregen",
    "Schematic.consumable_recovery_energyregen", "Schematic.consumable_recovery_allregen",
    "Schematic.consumable_recovery_megabacon",
    "Schematic.consumable_buff_buildingcost", "Schematic.consumable_buff_maxhealth",
    "Schematic.consumable_buff_meleecrit", "Schematic.consumable_buff_superspeed",
    "Schematic.assault_auto_t02", // original 2_Common Striker recipe; permanent starter
    "Schematic.trap_floor_track", // original DTG recipe, made available to local profiles
];
// One-time provisioning, not a refill or infinite-ammo cheat. These quantities are provisional.
const kStarterStock = {
    "Resource.wooditemdata": 100, "Resource.stoneitemdata": 100, "Resource.metalitemdata": 100,
    "Ammo.ammodatabulletslight": 100, "Ammo.ammodatabulletsmedium": 100,
    "Ammo.ammodatabulletsheavy": 50, "Ammo.ammodatashells": 30, "Ammo.ammodataenergycell": 100,
};
function ensureStarterStock(profile, theater) {
    const stats = profile.stats.attributes;
    if (stats.limbo_starter_stock_v4) return false;
    const wrapper = new ProfileWrapper(profile);
    const legacy = new ProfileWrapper(theater || {items:{}});
    for (const [templateId, quantity] of Object.entries(kStarterStock)) {
        // Never replace a positive existing balance or duplicate legacy ammunition.
        if (wrapper.getQuantity(templateId) > 0 || legacy.getQuantity(templateId) > 0) continue;
        wrapper.addQuantity(templateId, quantity);
    }
    stats.limbo_starter_stock_v4 = true;
    profile.markModified("stats");
    return true;
}

// Older versions saved ammo as one stack per round (huge, slow profiles). Merge them into one stack per type.
function mergeAmmoStacks(profile) {
    const first = new Map();
    let changed = false;

    for (const [id, item] of Object.entries(profile.items)) {
        const t = String(item.templateId || "");
        if (!t.toLowerCase().startsWith("ammo.")) continue;

        const key = t.toLowerCase();
        if (!first.has(key)) { first.set(key, item); continue; }

        first.get(key).quantity = (Number(first.get(key).quantity) || 0) + (Number(item.quantity) || 0);
        delete profile.items[id];
        changed = true;
    }

    return changed;
}

// Adds any missing ammo schematic to the profile. Returns true when something was added.
function ensureAmmoSchematics(profile) {
    const wrapper = new ProfileWrapper(profile);
    let added = mergeAmmoStacks(profile);

    for (const templateId of kStarterSchematics) {
        if (!getItem(templateId)) continue; // not in this build's game data
        if (wrapper.findTemplateId(templateId)) continue;

        wrapper.addItem({
            templateId,
            attributes: generateAttributes(templateId),
            quantity: 1,
        });
        added = true;
    }

    // Protect the provisioned instance, not the entire template family.
    added = require("./starterStriker").remember(profile) || added;

    // Restoration policy: the original recipe becomes available after the first real defense.
    const amplifier = "Schematic.outpostupgrade_stormshieldamplifier";
    if (require('./outposts').completedLevel(profile,1) >= 1 && getItem(amplifier) && !wrapper.findTemplateId(amplifier)) {
        wrapper.addItem({templateId:amplifier, attributes:generateAttributes(amplifier), quantity:1});
        added=true;
    }
    return added;
}

module.exports = { ensureAmmoSchematics, ensureStarterStock, kAmmoSchematics, kStarterSchematics, kStarterStock };
