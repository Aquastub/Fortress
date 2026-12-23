// Persist only earned outpost progress; do not unlock an unplayed region.
const kMinLevel = 1;
const kOutposts = [1, 2, 3, 4];
const kShieldStructure = "Outpost_StormShield";

// The profile reached kMinLevel, for a profile that just came out of the creation save. Never run twice.
const kRaised = new WeakSet();

function outpostLevels(stats) {
    const attributes = stats?.attributes;
    if (!attributes) return null;

    if (!attributes.limbo_outposts || typeof attributes.limbo_outposts !== "object")
        attributes.limbo_outposts = {};

    return attributes.limbo_outposts;
}

// Completed defenses are authoritative, including profiles which no longer retain lower-level quests.
function completedLevel(profile, number) {
    const pattern = new RegExp(`^Quest\\.outpostquest_t${number}_l(\\d+)$`, 'i');
    let level = 0;
    for (const item of Object.values(profile?.items || {})) {
        const match = pattern.exec(item.templateId || '');
        if (match && (['completed','claimed'].includes(String(item.attributes?.quest_state || item.attributes?.state || '').toLowerCase()) || Number(item.attributes?.[`completion_complete_outpost_${number}_${Number(match[1])}`]) >= 1))
            level = Math.max(level, Number(match[1]));
    }
    // The follow-up is issued only after claiming the first Stonewood defense.
    if (number === 1 && Object.values(profile?.items || {}).some(i => String(i.templateId).toLowerCase() === 'quest.homebaseonboardingafteroutpost')) level = Math.max(level, 1);
    return level;
}
function syncCompletedOutposts(profile) {
    const levels = outpostLevels(profile?.stats);
    if (!levels) return false;
    let changed = false;
    for (const n of kOutposts) {
        const current = levels[n] || {};
        const completed = completedLevel(profile,n);
        if (completed > (Number(current[kShieldStructure]) || 0)) {
            levels[n] = {...current, [kShieldStructure]: completed};
            changed = true;
        }
    }
    if (changed) profile.markModified('stats');
    return changed;
}

// Device installation is a separate quest from winning a defense. Only the original region counts.
function syncStructureQuests(profile, changes = []) {
    const levels = profile?.stats?.attributes?.limbo_outposts || {};
    const {completeQuest} = require('./quests');
    let changed = false;
    if (Number(levels[1]?.Outpost_HarvestingOptimizer) >= 1)
        changed = completeQuest(profile, 'Quest.outpostquest_harvesting', changes) || changed;
    if (Number(levels[2]?.Outpost_Fabricator) >= 1)
        changed = completeQuest(profile, 'Quest.outpostquest_fabricator', changes) || changed;
    return changed;
}
function activeDefense(profile, n) {
    const level = completedLevel(profile,n)+1;
    if (level > 6) return 0;
    return Object.values(profile?.items || {}).some(i => String(i.templateId).toLowerCase() === `quest.outpostquest_t${n}_l${level}` && String(i.attributes?.quest_state || i.attributes?.state).toLowerCase() === 'active') ? level : 0;
}
// Validate the installation separately from victory. The snapshot is authoritative for consumed stock.
function amplifierInstall(profile, n, level) {
    const installed = Number(profile.stats.attributes.limbo_outpost_installed?.[n]) || 0;
    const won = completedLevel(profile,n);
    if (level <= Math.max(installed,won)) return 'repeat';
    if (level !== won+1 || level !== activeDefense(profile,n)) return 'invalid';
    return 'new';
}
function recordAmplifier(profile,n,level) {
    const stats=profile.stats.attributes;
    stats.limbo_outpost_installed ||= {};
    stats.limbo_outpost_installed[n]=level;
    const levels=outpostLevels(profile.stats);
    levels[n]={...levels[n], [kShieldStructure]:Math.max(Number(levels[n]?.[kShieldStructure])||0,level)};
    profile.markModified('stats');
}
// Reconcile earned defense levels; true when something changed.
function raiseOutposts(profile) {
    const levels = outpostLevels(profile?.stats);
    if (!levels) return false;

    // No blanket deployment: an unplayed region must remain undeployed.
    let changed = syncCompletedOutposts(profile);
    changed = syncStructureQuests(profile) || changed;

    return changed;
}

// Startup and login sweep: every stored profile at once, one write per profile at most.
async function raiseAll(ProfileModel) {
    const profiles = await ProfileModel.find({ profileId: "profile0" });
    let raised = 0;

    for (const profile of profiles) {
        if (!raiseOutposts(profile)) continue;

        profile.markModified("stats");
        profile.rvn += 1;
        profile.commandRevision += 1;

        await profile.save();
        raised += 1;
    }

    if (raised) console.log(`[Limbo] ${raised} profile(s) had an outpost below level ${kMinLevel}; raised`);
    return raised;
}

// The one a profile that has just been made needs; the creation save writes it in one go.
function seed(profile) {
    return Boolean(profile) && raiseOutposts(profile);
}

// After the creation save: mark the profile so the first login's sweep doesn't pay for a second write.
function seeded(profile) {
    if (profile) kRaised.add(profile);
}

// On login: the same raise, saved here. True when something changed.
async function ensure(profile) {
    if (!profile) return false;

    if (kRaised.has(profile)) {
        kRaised.delete(profile);
    }
    else if (!raiseOutposts(profile)) {
        return false;
    }

    profile.markModified("stats");
    profile.rvn += 1;
    profile.commandRevision += 1;

    await profile.save();
    return true;
}

module.exports = { kMinLevel, raiseAll, seed, seeded, ensure, completedLevel, syncCompletedOutposts, syncStructureQuests, activeDefense, amplifierInstall, recordAmplifier };
