const { completeQuest, checkForCompleteQuests } = require("../../../util/quests");
const ProfileWrapper = require("../../../util/ProfileWrapper");

// The client calls QuestLogin when the quest log is opened: the co-op/dedicated split means the same call arrives on
// both sides of the matchmaker, and it is expected to hand back the quest items already in the profile (the payload
// itself carries them from the route, so this handler only has to make sure the states it returns are current).
module.exports = {
    name: "QuestLogin",
    handle: async (req, res, profile) => {
        if (!profile.items) return;

        const profileWrapper = new ProfileWrapper(profile);
        let changed = require("../../../util/outposts").syncStructureQuests(profile, req.mcp.profileChanges);

        for (const [guid, item] of Object.entries(profile.items)) {
            if (!item.templateId.startsWith("Quest.")) continue;

            // A quest that was left short of its objective counts but has every objective met is finished here rather
            // than waiting for the next stat tick: the quest log would otherwise re-open onto a ready quest marked
            // Active and do nothing with it.
            if (item.attributes.quest_state !== "Active") continue;
            const questData = require("../../../util/gameData").getItem(item.templateId);
            if (!questData || !Array.isArray(questData.Properties?.Objectives)) continue;

            const met = questData.Properties.Objectives.every((objective) =>
                item.attributes[`completion_${objective.ObjectiveStatHandle.RowName.toLowerCase()}`] >= objective.Count);
            if (!met) continue;

            completeQuest(profile, item.templateId, req.mcp.profileChanges);
            profileWrapper.updateAttribute(guid, "state", profile.items[guid].attributes.state);
            changed = true;
        }

        // A completed quest whose objectives were met from an earlier session is picked up here too; the check is
        // cheap and only fires on a quest it considers done.
        if (checkForCompleteQuests(profile, req.mcp.profileChanges)) changed = true;

        if (changed) await profile.save();
    }
};
