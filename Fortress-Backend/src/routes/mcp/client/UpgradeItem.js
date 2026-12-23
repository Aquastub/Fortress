const { getItem, getTable } = require("../../../util/gameData");
const ProfileWrapper = require("../../../util/ProfileWrapper");
const XPAccountItemLevels = getTable("XPAccountItemLevels");

module.exports = {
    name: "UpgradeItem",
    handle: async (req, res, profile) => {
        const { targetItemId } = req.body;
        if (!targetItemId) return res.status(400).json({ error: "missing_target_item_id" });

        const profileWrapper = new ProfileWrapper(profile);
        const targetItem = profile.items[targetItemId];
        if (!targetItem || !targetItem.templateId.startsWith("Schematic.")) return res.status(400).json({ error: "invalid_target_item" });

        const itemInfo = getItem(targetItem.templateId);
        if (!itemInfo) return res.status(400).json({ error: "missing_item_info" });

        const RowName = itemInfo.Properties?.LevelToXpHandle?.RowName;
        if (!RowName) return res.status(400).json({ error: "invalid_row_name" });

        const Row = XPAccountItemLevels.Rows[RowName];
        if (!Row) return res.status(400).json({ error: "invalid_row" });

        const level = targetItem.attributes?.level;
        const maxLevel = itemInfo.Properties?.MaxLevel;
        if (!Number.isSafeInteger(level) || level < 1 || !Number.isSafeInteger(maxLevel) || level >= maxLevel) return res.status(400).json({ error: "max_or_invalid_level" });
        const requiredSchematicXP = Row.Keys.find(key => key.Time === level);
        if (!Number.isSafeInteger(requiredSchematicXP?.Value) || requiredSchematicXP.Value <= 0) return res.status(400).json({ error: "invalid_required_xp" });
        
        const schematicXp = profileWrapper.getQuantity("AccountResource.schematicxp");
        if (schematicXp < requiredSchematicXP.Value) return res.status(400).json({ error: "insufficient_schematic_xp" });

        profileWrapper.removeQuantity("AccountResource.schematicxp", requiredSchematicXP.Value, req.mcp.profileChanges);
        profileWrapper.updateAttribute(targetItemId, "level", level + 1, req.mcp.profileChanges);

        await profile.save();
    }
};