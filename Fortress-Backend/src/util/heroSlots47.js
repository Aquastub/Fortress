const ProfileWrapper = require("./ProfileWrapper");
const { getItem, generateAttributes } = require("./gameData");
const TOKEN = "Token.extraslot";
const HEADROOM = 128;
function slotState(items) {
    let heroes = 0, tokens = 0;
    for (const item of Object.values(items || {})) {
        const template = String(item?.templateId || "").toLowerCase();
        if (template.startsWith("hero.")) heroes++;
        if (template === TOKEN.toLowerCase() && Number.isSafeInteger(item.quantity) && item.quantity > 0) tokens += item.quantity;
    }
    return { heroes, tokens, target: Math.ceil((heroes + HEADROOM) / HEADROOM) * HEADROOM };
}
// Grant the original OT6.5 ExtraSlot token through normal profile operations.
// Never reset existing tokens, heroes, or inventory. Refill in blocks only
// when the existing capacity runs low, using the authored stack limit.
function ensureHeroSlots(profile, changes = []) {
    if (profile?.profileId !== "profile0") return false;
    const definition = getItem(TOKEN);
    if (!definition) return false;
    const { heroes, tokens, target } = slotState(profile.items);
    if (tokens >= heroes + 32) return false;
    const wrapper = new ProfileWrapper(profile);
    const stackLimit = definition.Properties?.MaxStackSize || 1000;
    let remaining = target - tokens;
    for (const [id, item] of Object.entries(profile.items || {})) {
        if (String(item?.templateId).toLowerCase() !== TOKEN.toLowerCase() || !Number.isSafeInteger(item.quantity) || item.quantity <= 0) continue;
        const add = Math.min(remaining, Math.max(0, stackLimit - item.quantity));
        if (!add) continue;
        item.quantity += add;
        remaining -= add;
        profile.markModified(`items.${id}.quantity`);
        changes.push({ changeType: "itemQuantityChanged", itemId: id, quantity: item.quantity });
        if (!remaining) break;
    }
    while (remaining > 0) {
        const quantity = Math.min(stackLimit, remaining);
        wrapper.addItem({ templateId: TOKEN, attributes: generateAttributes(TOKEN), quantity }, changes);
        remaining -= quantity;
    }
    return true;
}
function advertisedHeroSlots(items) {
    const { tokens, target } = slotState(items);
    return Math.max(tokens, target);
}
// Original class buildings (OT6.5 MyFort/Buildings/Administration).
// Used only to restore the missing recruitment rows, not to unlock progression.
function availableClassMask(items) {
    const buildings=['militaryhq','techlab','dojo','survivalbunker'];
    const classes=['commando','constructor','ninja','outlander'];
    let mask=0;
    for (const item of Object.values(items || {})) {
        const template=String(item?.templateId || '').toLowerCase();
        for (let i=0;i<4;i++) {
            if(template===`hero.class_${classes[i]}` ||
               (template===`myfortbuilding.building_${buildings[i]}` && Number(item.attributes?.level)>0)) mask|=1<<i;
        }
    }
    return mask;
}
module.exports = { ensureHeroSlots, advertisedHeroSlots, slotState, availableClassMask };
