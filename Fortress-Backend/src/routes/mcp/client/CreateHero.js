const { getItem, generateAttributes } = require("../../../util/gameData");
const ProfileWrapper = require("../../../util/ProfileWrapper");
const variants = require("../../../util/heroVariants");
const screenshot50 = require("../../../util/heroScreenshot50");
const { ensureHeroSlots, slotState } = require("../../../util/heroSlots47");
const { completeQuest } = require("../../../util/quests");

module.exports = {
    name: "CreateHero",
    handle: async (req, res, profile) => {
        const { heroName, gender, heroTemplateId } = req.body;
        
        if (typeof heroName !== "string" || !heroName || !gender || typeof heroTemplateId !== "string" || !heroTemplateId) return res.status(400).json({ error: "missing_parameters" });
        if (!heroTemplateId.startsWith("Hero.")) return res.status(400).json({ error: "invalid_hero_template_id" });
        const item = getItem(heroTemplateId);
        if (!item) return res.status(400).json({ error: "invalid_hero_template_id" });

        if (heroName.toLowerCase() === "forcequest") {
            for (const key of Object.keys(profile.items)) {
                if (!profile.items[key].templateId.startsWith("Quest.")) continue;
                const quest = profile.items[key];
                if (quest.attributes.quest_state !== "Active") continue;
                completeQuest(profile, quest.templateId,  req.mcp.profileChanges);
            }

            await profile.save();
            return;
        }

        const profileWrapper = new ProfileWrapper(profile);

        // A freshly recruited hero starts at level 1 in 6.5 and is levelled with People XP from there.
        // generateAttributes already yields level 1 for a Hero; the old override to 20 skipped the whole
        // levelling loop, so the level is left alone here rather than re-stated.
        const attributes = generateAttributes(heroTemplateId);
        attributes.hero_name = heroName;
        attributes.gender = variants.normalizeGender(gender);
        if(!attributes.gender) return res.status(400).json({error:'invalid_gender'});
        screenshot50.learn(profile.items);
        const variant = variants.pickRecruit(item.templateId, attributes.gender, profile.items);
        attributes.ot65_variant = variant;
        attributes.ot65_voice_pitch = require("../../../util/heroVoice52").newPitch(profile.items,item.templateId);
        console.log(`[recruit50] ${item.templateId} gender=${attributes.gender} family=${variants.modelFamily(variant)} variant=${variant}`);

        const id = profileWrapper.addItem({
            templateId: item.templateId,
            attributes: attributes,
            quantity: 1
        }, req.mcp.profileChanges);

        if (!profile.items[profile.stats.attributes.defaultHeroId]?.templateId?.startsWith("Hero."))
            profileWrapper.updateStat("defaultHeroId", id, req.mcp.profileChanges);
        ensureHeroSlots(profile, req.mcp.profileChanges);
        await profile.save();
        const state = slotState(profile.items);
        console.log(`[recruit50] committed heroes=${state.heroes} extraSlotTokens=${state.tokens}`);
    }
};