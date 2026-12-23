const crypto = require("crypto");
const { excludedPairs, isExcluded } = require("./heroPairPolicy");
const catalog = require("./heroVariants.json");
const pairs = require("./heroPairCatalog.json");
const accessories = require("./heroAccessories42.json");
const rawMeshes = require("./heroRaw43.json");
const headDefaults = require("./heroHeadDefaults44.json");
const render = require("./heroRender45");
const { quarantined } = require("./heroCompatibility.json");
const blocked = new Set(quarantined);
const visual49 = require("./heroVisual49");
// Cooked OT6.5 CustomCharacterPart packages explicitly serialize bSinglePieceMesh=true.
// These bodies never render a separate head; their head aliases are not new faces.
const singlePieceBodies = new Set(require('./heroSinglePiece48.json'));


function normalizeGender(gender) {
    const value = String(gender ?? "").toLowerCase().split("::").pop();
    return ["1", "male", "m"].includes(value) ? 1 : ["2", "female", "f"].includes(value) ? 2 : 0;
}
function normalizeClass(template) {
    return String(template || "").toLowerCase().replace(/^hero\./, "").replace(/^class_/, "").replace(/^soldier$/, "commando");
}
function all(template, gender) {
    return catalog[normalizeClass(template)]?.[String(normalizeGender(gender))] || [];
}
const artsyPilot61 = "outlander_2__artsy61_ClassicOutlander";
// Update 65: explicitly enable the experimental imports.
const artsyEnabled61 = () => process.env.OT65_ARTSY61_PILOT === "1" && process.env.OT65_RAW_HEROES !== "0";
const ramirez61 = "commando_2__artsy61_ClassicRamirez";
const ramirezEnabled61 = () => artsyEnabled61() && process.env.OT65_ARTSY61_RAMIREZ === "1";
const artsy62 = new Set(["constructor_1__artsy62_ClassicConstructor", "commando_1__artsy62_ProtoCommando", "ninja_1__artsy62_ProtoNinja", "outlander_1__artsy62_ProtoClubkid", "outlander_2__artsy61_ClassicOutlander"]);
const nativeArtsy64 = "commando_1__artsy62_ProtoCommando";
const artsyQuarantined63 = id => (artsy62.has(id) && id !== nativeArtsy64 && !artsyEnabled61()) || (id === ramirez61 && !ramirezEnabled61());
function pool(template, gender) {
    const excluded = process.env.OT65_USE_LEGACY_HERO_EXCLUSIONS === "1" ? excludedPairs() : new Set();
    return all(template, gender).filter(id => (!artsy62.has(id) || id === nativeArtsy64 || artsyEnabled61()) && (id !== ramirez61 || ramirezEnabled61()) && !blocked.has(id) && visual49.allowed(id) && !isExcluded(id, excluded) && (process.env.OT65_RAW_HEROES !== "0" || !rawMeshes[id]));
}
function bodyKey(id) {
    return rawMeshes[id]?.mesh || pairs[id]?.[0] || id;
}
function pick(template, gender, randomInt = crypto.randomInt) {
    const choices = pool(template, gender);
    return choices.length ? choices[randomInt(choices.length)] : null;
}

// Model identity is independent of the hero's name, class, ID or level. The
// default head swatches come from the extracted OT6.5 CustomCharacterPart
// packages. Default equipment mirrors MakeHeroPartPlan in player.cpp.
function appearanceKey(id) {
    if (!Object.hasOwn(pairs, id)) return null;
    const [body, head] = pairs[id];
    const raw = rawMeshes[id];
    let part = accessories[id] || "";
    const defaults = singlePieceBodies.has(body) ? undefined : headDefaults[head];
    // A built-in head has no independently authored head swatch target.
    // Do not count unverified color-only aliases as distinct appearances.
    if (!raw && singlePieceBodies.has(body) && /^(?:HairColor_|[MF]_SkinColor_)/i.test(part)) part = "";
    if (part === defaults?.skin || part === defaults?.hair ||
        (body === "F_SML_Outlander" && ["F_SML_Outlander_02_Backpack_01", "F_SML_Outlander_02_Gauntlet_01"].includes(part)) ||
        (body === "M_Sml_Ninja_04" && part === "M_SML_Ninja_04_Backpack_01")) part = "";
    return JSON.stringify([raw?.mesh || body, raw?.combined || (!raw && singlePieceBodies.has(body)) ? "" : head, part].map(value => value.toLowerCase()));
}
const appearanceKeys = new Map(Object.keys(pairs).map(id => [id, appearanceKey(id)]));
const keyOf = id => appearanceKeys.get(id) || null;

// Older saves may have heroes without a saved variant. Reserve plausible stock
// body/head appearances without modifying or guessing a new appearance for them.
const stockBodies = {
    commando: {1: ["M_Med_Soldier_01", "MPR_M_Med_Soldier_Skinned"], 2: ["F_Med_Soldier_01"]},
    constructor: {1: ["M_L_Constructor_01"], 2: ["F_LRG_Constructor"]},
    ninja: {1: ["M_Sml_Ninja_04"], 2: ["F_S_Phantom"]},
    outlander: {1: ["M_S_Clubkid"], 2: ["F_SML_Outlander"]}
};
function rosterVariants(items) {
    const used = new Set();
    for (const hero of Object.values(items || {})) {
        if (!/^Hero\./i.test(hero?.templateId || "")) continue;
        const { gender, ot65_variant: id } = hero.attributes || {};
        if (valid(hero.templateId, gender, id)) {
            used.add(id);
            if ((process.env.OT65_RAW_HEROES === "0" || artsyQuarantined63(id)) && rawMeshes[id]) used.add(rawMeshes[id].fallback);
            continue;
        }
        const cls = normalizeClass(hero.templateId);
        for (const g of normalizeGender(gender) ? [normalizeGender(gender)] : [1, 2]) {
            for (const candidate of all(hero.templateId, g)) {
                if (!rawMeshes[candidate] && !accessories[candidate] && stockBodies[cls]?.[g]?.includes(pairs[candidate]?.[0])) used.add(candidate);
            }
        }
    }
    return used;
}

// Prefer new outfits, then different head/body pairs, then distinct cosmetics.
// A raw mesh shares the fallback appearance until the renderer has confirmed it.
function recruitmentKey(id, observations = new Map()) {
    const raw = rawMeshes[id];
    const observed = observations.get(id);
    if (raw && (artsyQuarantined63(id) || !observed || observed.mismatched || !observed.resolved?.has(id))) {
        return keyOf(raw.fallback);
    }
    return keyOf(id);
}
const pairKeys = new Map([...appearanceKeys].map(([id, key]) => [id, JSON.stringify(JSON.parse(key).slice(0, 2))]));
function recruitmentPair(id, observations) {
    const raw = rawMeshes[id];
    const observed = observations.get(id);
    if (raw && (artsyQuarantined63(id) || !observed || observed.mismatched || !observed.resolved?.has(id))) return pairKeys.get(raw.fallback);
    return pairKeys.get(id);
}
const baseId = id => id.replace(/__a\d+$/, '');

// The Update 45 report includes the resolved ID as well as the actual body.
// A same-body fallback can still change a face or remove an accessory. Never
// keep selecting a known failed combination just because its body matches.
function matchesReportedAppearance(id, observations) {
    const exact = observations.get(id);
    // An unverified raw mesh reserves its authored fallback, so a failed
    // fallback cannot be reintroduced under a new raw alias.
    const raw = rawMeshes[id];
    if (raw && (!exact || exact.mismatched || !exact.resolved?.has(id)) &&
        !matchesReportedAppearance(raw.fallback, observations)) return false;
    if (exact?.resolved && [...exact.resolved].some(resolved =>
        recruitmentKey(resolved, observations) !== recruitmentKey(id, observations))) return false;
    // A known failed base head/body in this new report also applies to its
    // accessory aliases, but never to other heads or outfits.
    const base = baseId(id), baseReport = observations.get(base);
    if (base !== id && baseReport?.resolved && [...baseReport.resolved].some(resolved =>
        recruitmentPair(resolved, observations) !== recruitmentPair(base, observations))) return false;
    return true;
}
function reservedAppearances(used, observations, unsafe) {
    const keys = new Set(), headBodyPairs = new Set(), uncertainFamilies = new Set();
    function reserve(id) {
        const key = recruitmentKey(id, observations), pair = recruitmentPair(id, observations);
        if (key) keys.add(key);
        if (pair) headBodyPairs.add(pair);
    }
    for (const id of used) {
        reserve(id);
        const exact = observations.get(id), base = observations.get(baseId(id));
        for (const observed of new Set([exact, base])) {
            if (!observed) continue;
            const resolvedFamilies = new Set();
            for (const resolved of observed.resolved || []) {
                reserve(resolved);
                const family = render.family(resolved);
                if (family) resolvedFamilies.add(family);
            }
            // With a native or otherwise unidentified fallback, its head and
            // accessories are unknown; reserve its whole visible body family.
            for (const actual of observed.families || []) {
                if (!resolvedFamilies.has(actual)) uncertainFamilies.add(actual);
            }
        }
        if (!exact) for (const actual of unsafe.get(render.family(id)) || []) uncertainFamilies.add(actual);
    }
    return { keys, headBodyPairs, uncertainFamilies };
}
function selectGrouped(ids, groupKey, randomInt, observations) {
    const groups = new Map();
    for (const id of ids) {
        const key = groupKey(id);
        if (!groups.has(key)) groups.set(key, new Map());
        const aliases = groups.get(key), identity = recruitmentKey(id, observations);
        // Keep aliases available, but never let them bias the probability of
        // selecting a particular appearance.
        if (!aliases.has(identity)) aliases.set(identity, []);
        aliases.get(identity).push(id);
    }
    const choices = [...groups.values()];
    const group = choices[randomInt(choices.length)];
    const identities = [...group.values()];
    const aliases = identities[randomInt(identities.length)];
    return aliases[randomInt(aliases.length)];
}
function pickUnused(template, gender, used, randomInt = crypto.randomInt, observations = render.read()) {
    const unsafe = render.unsafeFamilies(observations);
    const occupied = render.occupied(used, observations, unsafe);
    const {keys, headBodyPairs, uncertainFamilies} = reservedAppearances(used, observations, unsafe);
    const available = pool(template, gender).filter(id =>
        render.eligibleExact(id, uncertainFamilies, observations) &&
        matchesReportedAppearance(id, observations) && !keys.has(recruitmentKey(id, observations)));
    if (!available.length) return null;

    const newBodies = available.filter(id => !occupied.has(render.family(id)));
    if (newBodies.length) {
        // Prefer normal/raw models with clearly different silhouettes; optional
        // accessories are introduced after the available body/head combinations.
        const base = newBodies.filter(id => !accessories[id]);
        return selectGrouped(base.length ? base : newBodies, render.family, randomInt, observations);
    }
    const newPairs = available.filter(id => !headBodyPairs.has(recruitmentPair(id, observations)));
    if (newPairs.length) {
        const base = newPairs.filter(id => !accessories[id]);
        return selectGrouped(base.length ? base : newPairs, id => recruitmentPair(id, observations), randomInt, observations);
    }
    // There are no new body/head combinations, but actual unused cosmetic
    // combinations may remain (e.g. the only female Soldier body). Skip
    // redundant default swatches, aliases and known failed render attempts.
    return selectGrouped(available, id => recruitmentKey(id, observations), randomInt, observations);
}
// Uniqueness is a priority, not a capacity limit. Count actual roster owners
// rather than distinct IDs so repeated appearances are distributed evenly.
function pickRecruit(template, gender, items, randomInt = crypto.randomInt, observations = render.read()) {
    // Explicit experimental mode: try the newly converted outfit once, even if its native anchor is owned.
    // Do not assign it again after a known failure or to an existing owner.
    if (ramirezEnabled61() && pool(template, gender).includes(ramirez61) &&
        !rosterVariants(items).has(ramirez61) && !observations.get(ramirez61)?.mismatched) {
        console.log("[Ramirez61-v5] assigning ClassicRamirez to new female Soldier");
        return ramirez61;
    }
    if (artsyEnabled61()) {
        const owned = rosterVariants(items);
        const candidates = pool(template, gender).filter(id => artsy62.has(id) && id !== nativeArtsy64 && !owned.has(id) && !observations.get(id)?.mismatched);
        if (candidates.length) return candidates[randomInt(candidates.length)];
    }
    // The verified native prototype gets priority only when its visible appearance
    // is not already owned (including all old native aliases).
    const owned64 = rosterVariants(items);
    const unsafe64 = render.unsafeFamilies(observations);
    const reserved64 = reservedAppearances(owned64, observations, unsafe64);
    if (pool(template, gender).includes(nativeArtsy64) &&
        !reserved64.keys.has(recruitmentKey(nativeArtsy64, observations)) &&
        !render.occupied(owned64, observations, unsafe64).has(render.family(nativeArtsy64)) &&
        render.eligibleExact(nativeArtsy64, reserved64.uncertainFamilies, observations) &&
        matchesReportedAppearance(nativeArtsy64, observations)) return nativeArtsy64;
    const unique = pickUnused(template, gender, owned64, randomInt, observations);
    if (unique) return unique;
    const eligible = pool(template, gender).filter(id =>
        render.eligibleExact(id, new Set(), observations) && matchesReportedAppearance(id, observations));
    // Never force a known broken experimental part just to fill a slot.
    const safeRepeat = eligible.filter(id => observations.get(id)?.resolved?.has(id) || (!rawMeshes[id] && !accessories[id]));
    if (!safeRepeat.length) return "default";
    const counts = new Map();
    for (const hero of Object.values(items || {})) {
        if (!/^Hero\./i.test(hero?.templateId || "")) continue;
        const id = hero.attributes?.ot65_variant;
        const keys = new Set([recruitmentKey(id, observations)]);
        for (const resolved of observations.get(id)?.resolved || []) keys.add(recruitmentKey(resolved, observations));
        for (const key of keys) if (key) counts.set(key, (counts.get(key) || 0) + 1);
    }
    let minimum = Infinity;
    let candidates = [];
    for (const id of safeRepeat) {
        const count = counts.get(recruitmentKey(id, observations)) || 0;
        if (count < minimum) { minimum = count; candidates = []; }
        if (count === minimum) candidates.push(id);
    }
    // Only observed-good or authored base appearances can repeat. Prefer
    // observed-good variants when their roster ownership is equally low.
    const confirmed = candidates.filter(id => observations.get(id)?.resolved?.has(id));
    return selectGrouped(confirmed.length ? confirmed : candidates,
        id => recruitmentKey(id, observations), randomInt, observations);
}
function valid(template, gender, variant) {
    return typeof variant === "string" && all(template, gender).includes(variant);
}
module.exports = { pool, pick, pickUnused, pickRecruit, valid, normalizeGender, bodyKey, appearanceKey: keyOf, recruitmentKey, recruitmentPair, modelFamily: render.family, rosterVariants };
