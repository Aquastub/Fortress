const { ensureHeroSlots } = require("../../../util/heroSlots47");

module.exports = {
    name: "QueryProfile",
    // Refill the original hero slot token only when capacity runs low.
    handle: async (req, res, profile) => {
        if (!profile) return req.mcpError("Profile not found", 404);

        if (!profile.profileId) profile.profileId = req.query.profileId?.toString();

        let changed = false;
        // stats is created with a level/quest_manager block on signup; a profile written before
        // that existed has no stats. Repair the shape so the client's level and quest widgets
        // read real values instead of undefined.
        if (!profile.stats || !profile.stats.attributes) {
            profile.stats = {
                templateId: "profile_v2",
                attributes: {
                    level: 1,
                    xp: 0,
                    level_info: 0,
                    quest_manager: {
                        dailyLoginInterval: new Date().toISOString(),
                        dailyQuestRerolls: 1
                    }
                }
            };
            profile.markModified("stats");
            changed = true;
        }
        if (ensureHeroSlots(profile, req.mcp?.profileChanges || [])) changed = true;
        if (changed) await profile.save();
    }
};
