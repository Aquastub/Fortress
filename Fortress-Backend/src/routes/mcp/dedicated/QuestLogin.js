// The dedicated (match) side gets the same quest log call as the co-op client. The profile is already loaded by the
// middleware, so this only has to answer with the quest states it currently holds: a quest left finished but not
// completed is completed here so both sides agree on the state before the log is shown.
const { getItem } = require("../../../util/gameData");
const { completeQuest } = require("../../../util/quests");

module.exports = {
    name: "QuestLogin",
    handle: async (req, res, profile) => {
        if (!profile.items) return;

        let changed = require("../../../util/outposts").syncStructureQuests(profile, req.mcp.profileChanges);
        for (const [guid, item] of Object.entries(profile.items)) {
            if (!item.templateId.startsWith("Quest.")) continue;
            if (item.attributes.quest_state !== "Active") continue;

            const questData = getItem(item.templateId);
            if (!questData || !Array.isArray(questData.Properties?.Objectives)) continue;

            const met = questData.Properties.Objectives.every((objective) =>
                item.attributes[`completion_${objective.ObjectiveStatHandle.RowName.toLowerCase()}`] >= objective.Count);
            if (!met) continue;

            completeQuest(profile, item.templateId, req.mcp.profileChanges);
            changed = true;
        }

        if (changed) await profile.save();
    }
};
