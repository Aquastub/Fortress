const { getItem, generateAttributes } = require("../../../util/gameData");
const ProfileWrapper = require("../../../util/ProfileWrapper");
const buildCosts = require("../../../util/buildCosts");

// Highest level a MyTown building reaches. The client's building definitions each carry five
// StaticGameplayEffectsByLevel entries (levels 1-5) and no sixth, so 5 is the ceiling the data itself states.
const MAX_LEVEL = 5;

module.exports = {
    name: "UpgradeBuilding",
    handle: async (req, res, profile) => {
        const { buildingId } = req.body;
        if (!buildingId) return res.status(400).json({ error: "missing_target_item_id" });

        const profileWrapper = new ProfileWrapper(profile);
        const targetItem = profile.items[buildingId];
        if (!targetItem || !targetItem.templateId.startsWith("MyFortBuilding.")) return res.status(400).json({ error: "invalid_target_item" });

        const level = targetItem.attributes.level || 0;

        // Upgrade is only legal from a built, idle-at-that-level building. Without this a building could be pushed
        // past its state machine (CanBuild -> CanUpgrade -> Idle) by calling the operation directly.
        if (targetItem.attributes.buildingState !== "CanUpgrade" && targetItem.attributes.buildingState !== "Idle") {
            return res.status(400).json({ error: "building_cannot_upgrade" });
        }
        if (level >= MAX_LEVEL) return res.status(400).json({ error: "max_level" });

        const payment = require("../../../util/homebaseCosts").pay(profile, targetItem.templateId, level + 1);
        if (payment.error) return res.status(400).json(payment);
        req.mcp.profileChanges.push(...payment.changes);

        profileWrapper.updateAttribute(buildingId, "level", level + 1, req.mcp.profileChanges);

        // At the ceiling the building settles to Idle; below it, it stays open for the next upgrade.
        if (level + 1 >= MAX_LEVEL) {
            profileWrapper.updateAttribute(buildingId, "buildingState", "Idle", req.mcp.profileChanges);
        }

        await profile.save();
    }
};
