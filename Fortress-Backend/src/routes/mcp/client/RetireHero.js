// The "retire" variant of deleting a hero or a survivor: same removal, but the levels put into it are paid back as
// People XP (AccountResource.personnelxp), so retiring a levelled one is not a loss.
const { getItem, getTable } = require("../../../util/gameData");
const ProfileWrapper = require("../../../util/ProfileWrapper");
const XPHeroLevels = getTable("XPHeroLevels");
const XPAccountItemLevels = getTable("XPAccountItemLevels");

const kBonus = 0.1;
const { sacrificeXp } = require("../../../util/sacrificeXp");

// XPHeroLevels holds the total XP a hero has at each level (level 1 is 0), one row per level.
function heroXp(level) {
    return XPHeroLevels.Rows[String(level || 1)]?.XP || 0;
}

// Survivors (workers) level on the account item curves: each row has the XP of one level at a time.
function workerXp(templateId, level) {
    const rowName = getItem(templateId)?.Properties?.LevelToXpHandle?.RowName;
    const Row = rowName && XPAccountItemLevels.Rows[rowName];
    if (!Row) return 0;
    let xp = 0;
    for (let i = 0; i < (level || 1) - 1; i++) xp += Row.Keys[i]?.Value || 0;
    return xp;
}

module.exports = {
    name: "RetireHero",
    allowedProfiles: ["profile0"],
    handle: async (req, res, profile) => {
        const body = req.body || {};
        // The client names the hero; a survivor may come under another key.
        const heroId = body.heroId || body.targetItemId || body.itemId || body.workerId;
        if (!heroId) return res.status(400).json({ error: "missing_hero_id" });

        const hero = profile.items[heroId];
        const isHero = hero && hero.templateId.startsWith("Hero.");
        const isWorker = hero && hero.templateId.startsWith("Worker.");
        if (!isHero && !isWorker) return res.status(400).json({ error: "invalid_hero" });

        const profileWrapper = new ProfileWrapper(profile);

        const level = hero.attributes?.level;
        const base = isHero ? heroXp(level) : workerXp(hero.templateId, level);
        const gained = isWorker ? sacrificeXp(hero.templateId, level) : Math.floor(base * (1 + kBonus));
        if (gained === null) return res.status(400).json({error: "missing_sacrifice_curve"});

        if (profile.stats.attributes.defaultHeroId === heroId) {
            profileWrapper.updateStat("defaultHeroId", "", req.mcp.profileChanges);
        }

        if (isWorker) {
            for (const [id, item] of Object.entries(profile.items)) {
                if (!item.templateId.startsWith("MyFortBuilding.")) continue;
                const attributes = item.attributes || {};
                if (attributes.managerInstanceId === heroId)
                    profileWrapper.updateAttribute(id, "managerInstanceId", "", req.mcp.profileChanges);
                if (Array.isArray(attributes.workerInstanceIds) && attributes.workerInstanceIds.includes(heroId))
                    profileWrapper.updateAttribute(id, "workerInstanceIds",
                        attributes.workerInstanceIds.map((worker) => worker === heroId ? "" : worker), req.mcp.profileChanges);
            }
        }
        profileWrapper.deleteItem(heroId, req.mcp.profileChanges);
        if (gained > 0) profileWrapper.addQuantity("AccountResource.personnelxp", gained, req.mcp.profileChanges);

        await profile.save();

        if (gained > 0) {
            req.mcp.notifications = [{
                type: "ItemReward",
                primary: true,
                displayLevel: 0,
                overrideTier: 0,
                tier: 0,
                lootGranted: { persistentItems: [], worldItems: [], tierGroupName: hero.templateId.split(".")[1] },
            }];
            const found = profileWrapper.findTemplateId("AccountResource.personnelxp");
            if (found) req.mcp.notifications[0].lootGranted.persistentItems.push({
                itemGuid: found.key, itemType: found.value.templateId, quantity: gained, attributes: found.value.attributes
            });
        }
    }
};
