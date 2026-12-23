const { getItem, generateAttributes, getTable } = require("../../../util/gameData");
const ProfileWrapper = require("../../../util/ProfileWrapper");
const buildCosts = require("../../../util/buildCosts");


module.exports = {
    name: "UpgradeWorker",
    handle: async (req, res, profile) => {
        const { targetWorkerId } = req.body;
        if (!targetWorkerId) return res.status(400).json({ error: "missing_target_item_id" });

        const profileWrapper = new ProfileWrapper(profile);
        const targetItem = profile.items[targetWorkerId];
        if (!targetItem || !targetItem.templateId.startsWith("Worker.")) return res.status(400).json({ error: "invalid_target_item" });

        const definition = getItem(targetItem.templateId);
        const level = targetItem.attributes?.level;
        const maxLevel = definition?.Properties?.MaxLevel;

        // Nothing to upgrade at the ceiling; without this a worker could be pushed past the levels its definition has.
        if (!Number.isSafeInteger(level) || level < 1 || !Number.isSafeInteger(maxLevel) || level >= maxLevel) return res.status(400).json({ error: "max_level" });

        // A worker assigned to a building idles with it, so upgrading is refused while one is placed: the client's own
        // UI keeps the assign button away in that state and would otherwise leave the two disagreeing.
        if (targetItem.attributes.parentBuildingId) {
            const parent = profile.items[targetItem.attributes.parentBuildingId];
            if (parent && parent.attributes.buildingState !== "Idle") {
                return res.status(400).json({ error: "worker_assigned_to_busy_building" });
            }
        }

        const row = definition?.Properties?.LevelToXpHandle?.RowName;
        const cost = getTable('XPAccountItemLevels')?.Rows?.[row]?.Keys?.find(k=>k.Time===level)?.Value;
        if (!Number.isSafeInteger(cost) || cost <= 0) return res.status(400).json({error:'missing_xp_cost'});
        const changes = buildCosts.charge(profile,[{templateId:'AccountResource.personnelxp',quantity:cost}]);
        if (!changes) return res.status(400).json({error:'insufficient_personnel_xp'});
        req.mcp.profileChanges.push(...changes);

        profileWrapper.updateAttribute(targetWorkerId, "level", level + 1, req.mcp.profileChanges);

        await profile.save();
    }
};
