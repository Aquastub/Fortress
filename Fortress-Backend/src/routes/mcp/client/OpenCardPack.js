const { getItem, generateAttributes } = require("../../../util/gameData");
const ProfileWrapper = require("../../../util/ProfileWrapper");

const { packRewards } = require("../../../util/packLoot");

// credit to mercury for notification object
module.exports = {
    name: "OpenCardPack",
    handle: async (req, res, profile) => {
        const { cardPackItemId, selectionIdx } = req.body;
        if (!cardPackItemId) return req.mcpError("Card pack item not found");

        const cardPackItem = profile.items[cardPackItemId];
        if (!cardPackItem || !cardPackItem.templateId.startsWith("CardPack.") || cardPackItem.quantity < 1) return req.mcpError("Card pack item not found");

        const rewards = packRewards(cardPackItem.templateId);
        if (!rewards?.length || rewards.some(r => !getItem(r.templateId))) return req.mcpError("Unsupported card pack; it has not been consumed");
        console.log(`Opening card pack ${cardPackItem.templateId}`);
        
        const profileWrapper = new ProfileWrapper(profile);
        profileWrapper.removeItemQuantity(cardPackItemId, 1, req.mcp.profileChanges);
        
        const notification = {
            client_request_id: "",
            displayLevel: 0,
            lootGranted: {
              persistentItems: [],
              worldItems: [],
              tierGroupName: cardPackItem.templateId.split(".")[1],
            },
            overrideTier: 0,
            primary: true,
            tier: 0,
            tierGroupName: cardPackItem.templateId.split(".")[1],
            type: "cardPackResult"
        };

        for (const reward of rewards) {
            let guid;
            if (/^(AccountResource|Currency)\./.test(reward.templateId)) {
                profileWrapper.addQuantity(reward.templateId,reward.quantity,req.mcp.profileChanges);
                guid=profileWrapper.findTemplateId(reward.templateId).key;
            } else {
                guid=profileWrapper.addItem({templateId:reward.templateId,attributes:generateAttributes(reward.templateId),quantity:reward.quantity},req.mcp.profileChanges);
            }
            notification.lootGranted.persistentItems.push({itemGuid:guid,itemType:reward.templateId,quantity:reward.quantity,attributes:profile.items[guid].attributes});
        }

        req.mcp.notifications = [notification];
        await profile.save();
    }
};