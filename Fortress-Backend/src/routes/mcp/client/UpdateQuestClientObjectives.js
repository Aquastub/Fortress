const { advanceObjectives } = require("../../../util/quests");

module.exports = {
    name: "UpdateQuestClientObjectives",
    handle: async (req, res, profile) => {
        let changed = req.body.advance && advanceObjectives(profile, req.body.advance, true, req.mcp.profileChanges);
        const shieldChanged = require("../../../util/outposts").syncCompletedOutposts(profile);
        if (changed || shieldChanged) await profile.save();
    }
};