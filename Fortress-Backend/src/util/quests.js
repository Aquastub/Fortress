const { getItem, generateAttributes } = require("./gameData");
const ProfileWrapper = require("../util/ProfileWrapper");

const normalizedStat = (value) => String(value || "").toLowerCase();
const isActive = (item) => normalizedStat(item?.attributes?.quest_state || item?.attributes?.state) === "active";

const addQuest = (profile, questId, ApplyProfileChanges = []) => {
    const profileWrapper = new ProfileWrapper(profile);
    const quest = getItem(questId);
    if (!quest) {
        console.error(`Quest data ${questId} not found`);
        return null;
    }

    const questTemplateId = quest.templateId;
    if (profileWrapper.findTemplateId(questTemplateId) !== null) return null; // no duplicate quest items

    const questItem = {
        templateId: questTemplateId,
        attributes: generateAttributes(questTemplateId),
        quantity: 1
    };

    return profileWrapper.addItem(questItem, ApplyProfileChanges);
};

// Completes a quest. Rewards are normally claimed through ClaimQuestReward; tutorial fast-forward is the
// one path that deliberately claims immediately so it can also add the next onboarding quest.
const completeQuest = (profile, questId, ApplyProfileChanges = [], options = {}) => {
    const profileWrapper = new ProfileWrapper(profile);
    const quest = getItem(questId);
    if (!quest) {
        console.error(`Quest data ${questId} not found`);
        return false;
    }

    const profileQuest = profileWrapper.findTemplateId(quest.templateId);
    if (!profileQuest) return false;

    const questItem = profileQuest.value;
    if (!isActive(questItem)) return false;

    const rewards = Array.isArray(quest.Properties?.Rewards) ? quest.Properties.Rewards : [];
    const claimNow = options.autoClaim === true;
    const newState = rewards.length && !claimNow ? "Completed" : "Claimed";

    for (const objective of quest.Properties?.Objectives || []) {
        const statName = normalizedStat(objective.ObjectiveStatHandle?.RowName);
        if (!statName) continue;
        const attributeName = `completion_${statName}`;
        const current = Number(questItem.attributes?.[attributeName] || 0);
        const value = Math.max(current, Number(objective.Count) || 0);
        if (current === value) continue;
        questItem.attributes[attributeName] = value;
        ApplyProfileChanges.push({
            changeType: "itemAttrChanged",
            itemId: profileQuest.key,
            attributeName,
            attributeValue: value
        });
    }

    profileWrapper.updateAttribute(profileQuest.key, "state", newState, ApplyProfileChanges);
    profileWrapper.updateAttribute(profileQuest.key, "quest_state", newState, ApplyProfileChanges);
    profileWrapper.updateAttribute(profileQuest.key, "last_state_change_time", new Date().toISOString(), ApplyProfileChanges);
    profileWrapper.updateAttribute(profileQuest.key, "bAllObjectivesComplete", true, ApplyProfileChanges);

    if (claimNow) {
        for (const reward of rewards) {
            const { ItemDefinition, Quantity } = reward;
            const rewardName = String(ItemDefinition || "").split(/[.:]/).pop();
            const rewardDef = getItem(rewardName);
            if (!rewardDef) {
                console.error(`Reward data ${ItemDefinition} not found`);
                continue;
            }
            if (rewardDef.prefix === "Quest") {
                addQuest(profile, rewardDef.Name, ApplyProfileChanges);
            } else {
                profileWrapper.addQuantity(rewardDef.templateId, Number(Quantity) || 1, ApplyProfileChanges);
            }
        }
    }

    profile.markModified(`items.${profileQuest.key}.attributes`);
    return true;
};

const advanceObjectives = (profile, advance, isClient, ApplyProfileChanges = []) => {
    if (!Array.isArray(advance) || !profile?.items) return false;
    let changed = false;

    for (const entry of advance) {
        const statName = normalizedStat(entry?.statName);
        const amount = Math.floor(Number(entry?.count));
        if (!statName || !Number.isFinite(amount) || amount <= 0) continue;

        for (const [questId, item] of Object.entries(profile.items)) {
            if (!String(item.templateId || "").startsWith("Quest.") || !isActive(item)) continue;
            const questData = getItem(item.templateId);
            const objectives = questData?.Properties?.Objectives;
            if (!Array.isArray(objectives)) continue;

            const objective = objectives.find((candidate) =>
                normalizedStat(candidate.ObjectiveStatHandle?.RowName) === statName ||
                (candidate.AlternativeStatHandles || []).some(handle => normalizedStat(handle.RowName) === statName));
            if (!objective) continue;

            const target = Math.max(0, Math.floor(Number(objective.Count) || 0));
            const attributeName = `completion_${normalizedStat(objective.ObjectiveStatHandle?.RowName)}`;
            const current = Math.max(0, Math.floor(Number(item.attributes?.[attributeName]) || 0));
            const next = Math.min(target, current + amount);
            if (next === current) continue;

            item.attributes[attributeName] = next;
            profile.markModified(`items.${questId}.attributes.${attributeName}`);
            ApplyProfileChanges.push({
                changeType: "itemAttrChanged",
                itemId: questId,
                attributeName,
                attributeValue: next
            });
            changed = true;
        }
    }

    if (changed) checkForCompleteQuests(profile, ApplyProfileChanges);
    return changed;
};

function checkForCompleteQuests(questProfile, ApplyProfileChanges = []) {
    if (!questProfile?.items) return false;
    let changed = false;

    for (const [guid, quest] of Object.entries(questProfile.items)) {
        if (!String(quest.templateId || "").startsWith("Quest.") || !isActive(quest)) continue;

        const questData = getItem(quest.templateId);
        const objectives = questData?.Properties?.Objectives;
        if (!Array.isArray(objectives) || !objectives.length) continue;

        const complete = objectives.every((objective) => {
            const statName = normalizedStat(objective.ObjectiveStatHandle?.RowName);
            return statName && Number(quest.attributes?.[`completion_${statName}`] || 0) >= Number(objective.Count || 0);
        });
        if (complete && completeQuest(questProfile, quest.templateId, ApplyProfileChanges)) changed = true;
    }
    return changed;
}

module.exports = {
    addQuest,
    completeQuest,
    advanceObjectives,
    checkForCompleteQuests
};
