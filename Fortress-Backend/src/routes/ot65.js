// OTGameServer: OT6.5 mission, loadout, inventory, outpost and reward routes.

const crypto = require("crypto");
const heroVariants = require("../util/heroVariants");
const screenshot50 = require("../util/heroScreenshot50");
const heroEmotes49 = require("../util/heroEmotes49");
const ProfileModel = require("../model/profile");
const ProfileWrapper = require("../util/ProfileWrapper");
const buildCosts = require("../util/buildCosts");
const { getItem, getAllItems } = require("../util/gameData");
const { ammoAsset } = require("../util/ammoAssets");
const quests = require("../util/quests");
const starter = require("../util/starter");
const tutorial = require("../util/tutorial");
const {completedLevel,syncCompletedOutposts,syncStructureQuests,activeDefense,amplifierInstall,recordAmplifier} = require("../util/outposts");
const worldInfo = require("../../common/world_info.json");
const {displayedRewards} = require("../util/dailyMissionRewards");
const regionAccess = require("../util/regionAccess");
const {victoryBadge}=require("../util/missionBadges");

const kMaxHarvestTier = 4;
const kMaxZoneStack = 999;
// Hard ceiling on how many entries one leave report or resource list may carry.
const kMaxReportEntries = 16384;

// The zone/leave path holds the whole report in memory. Past this many
// leaves without a restart the process is recycled instead of creeping
// towards the V8 heap limit.
const kMaxLeavesPerProcess = 250;let leavesSinceStart = 0;

const kZoneItemFolders = {
    Ingredient: "/Game/Loot/Ingredients",
    Resource: "/Game/Loot/ResourcePickups",
    Ammo: "/Game/Weapons/AmmoItemData",
};

const kZoneResources = new Set([
    "wooditemdata",
    "stoneitemdata",
    "metalitemdata",
]);

const kBluGloTemplate = "AccountResource:blugloitemdata";
// BluGlo is mission-local, obtained from the world, not a starter grant.
const kBluGloWorldItem =
    "/Game/Missions/Secondary/BluGlo/BluGloWorldItemData.BluGloWorldItemData";


// ---------------------------------------------------------------------------
// Atlas / placement-actor hardening.
//
// In the 2016 build the gameserver's ApplyBuildingDamage hook assumes every
// thing it is handed is a real building: it reads a FortHealthSet off the
// actor and does the shield/health maths on it. The Atlas is a
// PlayerSpawnPlacementActor, has no such attribute set, and the read lands on
// garbage or null -- the first husk hit kills the process. The front end also
// happily swaps an Atlas mesh/pawn while the damage delegate is still bound.
//
// The four helpers below are what the DLL-side hook should be calling instead:
//   atlasPlacementOf  - is this thing an Atlas at all
//   atlasHealthOf     - FortHealthSet-or-nothing, never a lie
//   atlasStateOf      - the live objective record, or null
//   atlasDamageReport - one flattened, JSON-safe damage description
// They never throw, never mutate, and always return a value the caller can
// test, so a bad Atlas can degrade the mission but cannot take the server out.
// ---------------------------------------------------------------------------

// Template/class names every Atlas (and its placement shim) carries.
const kAtlasTokens = [
    "playplacementactor",
    "playerspawnplacementactor",
    "placementspawn",
    "atlasplacement",
    "atlas",
];

// Templates that are the plateau itself rather than a husk target.
const kAtlasShellTokens = [
    "atlasplacement",
    "playerspawnplacement",
    "serverspawnpoint",
];

// A health attribute set is only trusted if it is one of these.
const kHealthSetNames = [
    "forthealthset",
    "forschhealth",
    "shielrelset",
    "shielset",
    "healthset",
];

function tokenOf(value) {
    return String(value ?? "")
        .split(/[.:/\s]/)
        .pop()
        .toLowerCase()
        .replace(/_c$/, "");
}

function hasAnyToken(value, tokens) {
    const token = tokenOf(value);

    if (!token) return false;

    return tokens.some(
        (entry) => token.includes(entry)
    );
}


// True when the actor is an Atlas or an Atlas placement shim.
function isAtlasActor(actor) {
    if (!actor || typeof actor !== "object") return false;

    const names = [
        actor.className,
        actor.className_,
        actor.staticClass,
        actor.templateId,
        actor.assetPath,
        actor.asset_path,
        actor.Name,
        actor.name,
        actor.objectName,
    ];

    return names.some((value) =>
        hasAnyToken(value, kAtlasTokens)
    );
}


// The Atlas placement shim is the thing that actually owns health.
function isAtlasShell(actor) {
    if (!actor || typeof actor !== "object") return false;

    return [
        actor.className,
        actor.templateId,
        actor.assetPath,
    ].some((value) =>
        hasAnyToken(value, kAtlasShellTokens)
    );
}


function numberIn(value, fallback) {
    const n = Number(value);

    return Number.isFinite(n) ? n : fallback;
}


// Pull an attribute set only if it really is a health set.
// Anything else (or nothing) returns null so the caller can fall back.
function atlasHealthOf(actor) {
    if (!actor || typeof actor !== "object") return null;

    const candidates = [
        actor.healthSet,
        actor.FortHealthSet,
        actor.attributeSet,
        actor.AttributeSet,
        actor.healthAttributes,
    ];

    for (const set of candidates) {
        if (set && typeof set === "object") return set;
    }

    // A few builds expose the set only through a getter.
    const getters = [
        actor.getHealthSet,
        actor.GetHealthSet,
        actor.getAttributeSet,
        actor.GetAttributeSet,
    ];

    for (const getter of getters) {
        if (typeof getter !== "function") continue;

        try {
            const set = getter.call(actor);

            if (set && typeof set === "object") return set;
        }
        catch {
            // A throwing getter must not escape into the damage path.
        }
    }

    return null;
}


// Values live either on the set or, on some builds, on the actor itself.
function healthValue(actor, set, keys, fallback) {
    const readFrom = (holder) => {
        if (!holder || typeof holder !== "object") return undefined;

        for (const key of keys) {
            const value = holder[key];

            if (value !== undefined && value !== null) {
                return value;
            }
        }

        return undefined;
    };

    const value =
        readFrom(set) ??
        readFrom(actor);

    return numberIn(value, fallback);
}


// One consistent picture of the Atlas' hit points, clamped and ordered so
// the UI never sees current > max or a negative.
function atlasVitals(actor) {
    const set = atlasHealthOf(actor);

    let maxHealth = healthValue(
        actor,
        set,
        ["maxHealth", "MaxHealth", "Max_Health", "healthMax"],
        0
    );

    let health = healthValue(
        actor,
        set,
        ["currentHealth", "CurrentHealth", "Health", "health"],
        maxHealth
    );

    let shield = healthValue(
        actor,
        set,
        ["shield", "Shield", "currentShield", "CurrentShield"],
        0
    );

    let maxShield = healthValue(
        actor,
        set,
        ["maxShield", "MaxShield", "shieldMax"],
        0
    );

    if (maxHealth <= 0 && health > 0) {
        maxHealth = health;
    }

    if (maxShield <= 0 && shield > 0) {
        maxShield = shield;
    }

    health = Math.min(Math.max(0, health), Math.max(0, maxHealth));
    shield = Math.min(Math.max(0, shield), Math.max(0, maxShield));

    return {
        known: !!set,
        health,
        maxHealth,
        shield,
        maxShield,
        alive: known(set) ? health > 0 : true,
    };

    function known(s) {
        return !!s && maxHealth > 0;
    }
}


// The live objective record for an Atlas, if the mission subsystem made one.
// This is the pointer the DLL dereferences blind today.
function atlasStateOf(actor) {
    if (!actor || typeof actor !== "object") return null;

    const state =
        actor.atlasState ||
        actor.AtlasState ||
        actor.objective ||
        actor.Objective ||
        actor.missionObjective;

    if (state && typeof state === "object") return state;

    return null;
}


// Objective status normalised to the enum the game compares against.
const kStatusMap = new Map([
    ["invalid", "Invalid"],
    ["notstarted", "NotStarted"],
    ["not_started", "NotStarted"],
    ["inprogress", "InProgress"],
    ["in_progress", "InProgress"],
    ["active", "InProgress"],
    ["started", "InProgress"],
    ["success", "Success"],
    ["succeeded", "Success"],
    ["complete", "Success"],
    ["completed", "Success"],
    ["failed", "Failed"],
    ["failure", "Failed"],
    ["abandoned", "Abandoned"],
]);

function atlasStatusOf(actor) {
    const state = atlasStateOf(actor);
    const raw = String(
        state?.status ??
        state?.missionStatus ??
        actor?.status ??
        ""
    ).toLowerCase();

    if (raw) {
        const mapped = kStatusMap.get(raw);

        if (mapped) return mapped;
    }

    const ended = !!(state?.bCompleted || state?.bFailed);

    if (ended) {
        return state.bCompleted ? "Success" : "Failed";
    }

    const started =
        state?.bStarted ||
        state?.bIsPlaying ||
        state?.startedAt ||
        actor?.bStarted;

    return started ? "InProgress" : "NotStarted";
}


// True when something is safe to run objective/UI updates on.
function atlasReady(actor) {
    return !!atlasStateOf(actor) &&
        atlasStatusOf(actor) === "InProgress";
}


// One frozen damage description, safe to JSON.stringify and to log.
function atlasDamageReport(actor, damage, causer) {
    const vitals = atlasVitals(actor);

    worker: {
        if (vitals.known) break worker;

        console.warn(
            "[OT6.5] atlas took damage without a health set, using defaults"
        );
    }

    return {
        atlas: {
            identity: tokenOf(
                actor?.objectName || actor?.Name || actor?.className
            ) || "atlas",
            health: vitals.health,
            maxHealth: vitals.maxHealth,
            shield: vitals.shield,
            maxShield: vitals.maxShield,
            status: atlasStatusOf(actor),
            ready: atlasReady(actor),
        },

        damage: {
            amount: Math.max(0, numberIn(damage?.amount ?? damage?.Damage, 0)),
            dealt: Math.max(0, numberIn(damage?.applied ?? damage?.amount, 0)),
            crit: !!(damage?.bCriticalHit || damage?.crit),
            source: tokenOf(
                causer?.type || causer?.className || causer?.templateId
            ) || "unknown",
            element: String(
                damage?.element || damage?.damageType || "none"
            ).toLowerCase(),
            left: vitals.health,
            broke: vitals.known && vitals.health <= 0,
        },

        at: Date.now(),
    };
}


// Coalesce per-Atlas reports so a wave does not spam the socket.
const kAtlasReportIntervalMs = 100;
const kAtlasReportLimit = 64;
const kAtlasReports = new Map();

function publishAtlasDamage(emit, accountId, actor, damage, causer) {
    if (typeof emit !== "function") return null;

    try {
        const id = String(
            actor?.objectName ||
            actor?.Name ||
            actor?.id ||
            "atlas"
        );

        const last = kAtlasReports.get(id) || 0;
        const now = Date.now();

        // Always let the killing blow through, throttle the rest.
        const report = atlasDamageReport(actor, damage, causer);

        if (now - last < kAtlasReportIntervalMs &&
            !report.damage.broke) {
            return report;
        }

        if (kAtlasReports.size >= kAtlasReportLimit &&
            !kAtlasReports.has(id)) {
            kAtlasReports.delete(kAtlasReports.keys().next().value);
        }

        kAtlasReports.set(id, now);

        emit("atlas_damaged", {
            accountId,
            ...report,
        });

        return report;
    }
    catch (error) {
        // A broken report must never abort the damage itself.
        console.warn(
            `[OT6.5] atlas damage report failed: ${error.message}`
        );

        return null;
    }
}


function clientIp(req) {
    return (req.socket.remoteAddress || "").replace(/^::ffff:/, "");
}

function isLoopback(req) {
    const ip = clientIp(req);
    return ip === "127.0.0.1" || ip === "::1";
}

function isLocal(req) {
    const ip = clientIp(req);

    if (isLoopback(req)) return true;

    const p = ip.split(".").map(Number);

    if (p.length !== 4 ||
        p.some((n) => !(n >= 0 && n <= 255))) {
        return false;
    }

    return p[0] === 10 ||
        (p[0] === 172 && p[1] >= 16 && p[1] <= 31) ||
        (p[0] === 192 && p[1] === 168) ||
        p[0] === 26 ||
        (p[0] === 100 && p[1] >= 64 && p[1] <= 127);
}


// JSON escaping for all externally supplied strings.
function jsonSafe(value) {
    return String(value ?? "").replace(/[\\"]/g, "\\$&")
        .replace(/[\u0000-\u001f]/g, (c) => {
            const escapes = {
                "\b": "\\b",
                "\f": "\\f",
                "\n": "\\n",
                "\r": "\\r",
                "\t": "\\t",
            };

            return escapes[c] || `\\u${c.charCodeAt(0).toString(16).padStart(4, "0")}`;
        });
}


// Game data reward mappings.
const kZoneCardPacks = {
    zcp_schematicxp: "zonecardpack_resources_schematicxp",
    zcp_heroxp: "zonecardpack_resources_personnelxp",
    zcp_personnelxp: "zonecardpack_resources_personnelxp",
    zcp_reagent_c: "zonecardpack_resources_parts",
    zcp_power: "zonecardpack_resources_power",
    zcp_parts: "zonecardpack_resources_parts",
};

const kOreTiers = {
    malachite: "03",
    obsidian: "04",
};

const kCrystalTiers = {
    shadowshard: "05",
    sunbeam: "06",
};


function profileItemOf(itemType) {
    const [type, name] = String(itemType || "").split(":");

    if (!type || !name) return null;

    const direct = getItem(`${type}.${name}`);
    if (direct?.prefix === type) return direct.templateId;
    if (type === "CardPack") {
        const tier = name.match(/_(t\d+)(?:_|$)/);

        if (tier) {
            const base = name.slice(0, tier.index);
            const pack = kZoneCardPacks[base];

            if (pack) return `CardPack.${pack}_${tier[1]}`;
        }

        const ore = name.match(/^zcp_ore_(malachite|obsidian)_/i);

        if (ore) {
            return `CardPack.zonecardpack_world_ore_t${kOreTiers[ore[1].toLowerCase()]}`;
        }

        const crystal = name.match(/^zcp_crystal_(shadowshard|sunbeam)_/i);

        if (crystal) {
            return `CardPack.zonecardpack_world_crystal_t${kCrystalTiers[crystal[1].toLowerCase()]}`;
        }

        const outpostHeroXp = name.match(/^zcp_heroxp_outpost_theater([34])$/i);

        if (outpostHeroXp) {
            return `CardPack.zonecardpack_resources_personnelxp_t0${outpostHeroXp[1]}`;
        }

        return null;
    }

    if (type === "AccountResource") {
        return `AccountResource.${name}`;
    }

    return null;
}


function missionRewards(theaterId, missionGuid) {
    const theater = (worldInfo.missions || [])
        .find((m) => m.theaterId === theaterId);

    const mission = theater &&
        (theater.availableMissions || [])
            .find((m) => m.missionGuid === missionGuid);

    if (!mission) return null;

    const items = [...(displayedRewards(mission,theaterId).items || [])];

    const alerts = (worldInfo.missionAlerts || [])
        .find((a) => a.theaterId === theaterId);

    const alert = alerts &&
        (alerts.availableMissionAlerts || [])
            .find((a) => a.tileIndex === mission.tileIndex);

    if (alert) {
        items.push(...(alert.missionAlertRewards?.items || []));
    }

    return items;
}


function questState(item) {
    return String(
        item?.attributes?.quest_state ??
        item?.attributes?.state ??
        ""
    ).toLowerCase();
}


function missionProgress(theaterId, missionGuid, profile, outpostNumber = 0) {
    const missionTheater = (worldInfo.missions || [])
        .find((entry) => entry.theaterId === theaterId);

    const mission = missionTheater &&
        (missionTheater.availableMissions || [])
            .find((entry) => entry.missionGuid === missionGuid);

    if (!mission) return [];

    const theater = (worldInfo.theaters || [])
        .find((entry) => entry.uniqueId === theaterId);

    const theaterTag = (theater?.runtimeInfo?.theaterTags?.gameplayTags || [])
        .map((entry) => entry.tagName || "")
        .find((tag) => /^Stat\.Theater\.PvE0[1-4]$/i.test(tag));

    const region = theaterTag &&
        theaterTag.match(/PvE(0[1-4])/i)?.[1];

    const generatorPath =
        mission.missionGenerator ||
        "";

    const generator = generatorPath
        .split(".")
        .pop()
        .replace(/^MissionGen_/, "")
        .replace(/_C$/, "");

    const advances = [];

    const add = (statName) => {
        advances.push({
            statName,
            count: 1,
        });
    };

    // Outpost and onboarding quest progression.
    if (outpostNumber >= 1 && outpostNumber <= 4) {
        const activeOutpost = Object.values(profile?.items || {})
            .find((item) => {
                const match = String(item.templateId || "")
                    .match(new RegExp(
                        `^Quest\\.outpostquest_t${outpostNumber}_l(\\d)$`,
                        "i"
                    ));

                return match && questState(item) === "active";
            });

        const level = activeOutpost?.templateId
            .match(/_l(\d)$/i)?.[1];

        if (level) {
            add(`complete_outpost_${outpostNumber}_${level}`);
        }
    }
    else if (region &&
        !/^TheOutpost_|^Onboarding_/.test(generator)) {

        add(`complete_pve${region}`);

        const difficultyRow =
            mission.missionDifficultyInfo?.rowName || "";

        const difficulty = difficultyRow
            .match(/(?:Zone)([1-5])$/i)?.[1];

        if (difficulty) {
            add(`complete_pve${region}_diff${difficulty}`);
        }
    }

    if (/(?:^|_)(?:1Gate|2Gates|3Gates|4Gates)$/.test(generator)) {
        add("complete_gate");
    }

    if (/(?:RetrieveTheData|(?:^|_)RtD$)/i.test(generator)) {
        add("complete_retrievedata");
    }

    const heroId = profile?.stats?.attributes?.defaultHeroId;
    const hero = heroId && profile.items?.[heroId];

    const heroClass = String(hero?.templateId || "")
        .toLowerCase()
        .match(/^hero\.class_(commando|constructor|ninja|outlander)$/)?.[1];

    if (heroClass) {
        add(`complete_${heroClass}`);
    }

    return advances;
}


// World item paths.
const kBackpackTypes = [
    ["/Game/Weapons/WeaponItemData/", "Weapon"],
    ["/Game/Weapons/AmmoItemData/", "Ammo"],
    ["/Game/Items/Traps/", "Trap"],
    ["/Game/ItemData/Traps/", "Trap"],
    ["/Game/Building/ItemData/Traps/", "Trap"],
    ["/Game/Items/Consumables/", "Food"],
    ["/Game/Loot/Consumables/", "Food"],
];


function templateIdOfPath(path) {
    const name = path.split(".").pop().toLowerCase();

    const type = kBackpackTypes
        .find(([prefix]) => path.toLowerCase().startsWith(prefix.toLowerCase()));

    return `${type ? type[1] : "WorldItem"}.${name}`;
}


// The world inventory excludes persistent stacks from the backpack.
// Resources, ingredients and ammunition are all handled through
// the campaign-profile material delta mechanism.
function isTemporaryStock(item) {
    const template = String(item.templateId || "").toLowerCase();
    const asset = String(item.attributes?.asset_path || "").toLowerCase();

    if (/bluglo(?:world)?itemdata$/.test(template) || /bluglo(?:world)?itemdata$/.test(asset)) return true;
    if (template.startsWith("ammo.") ||
        template.startsWith("ingredient.") ||
        template.startsWith("resource.")) {
        return true;
    }

    if (kZoneResources.has(template.split(".")[1])) {
        return true;
    }

    return kZoneResources.has(asset.split("/").pop()?.split(".")[0]);
}


// Translate a world asset path into a profile template.
function materialTemplateIdOfPath(path) {
    if (!path || typeof path !== "string") return null;

    if (/bluglo(world)?itemdata$/i.test(path)) {
        return kBluGloTemplate.replace(":", ".");
    }

    const name = path.split(".").pop().toLowerCase();

    const type = Object.entries(kZoneItemFolders)
        .find(([, folder]) => path.toLowerCase().startsWith(folder.toLowerCase() + "/"));

    if (!type) return null;
    const asset = type[0] === "Ammo" ? ammoAsset(`Ammo.${name}`) : null;
    return `${type[0]}.${asset ? asset.toLowerCase() : name}`;
}


function heroAssetOf(templateId) {
    const data = getItem(templateId);

    if (data?.Name) return data.Name;

    return templateId
        .split(".")[1]
        .split("_")
        .map((part) =>
            part.charAt(0).toUpperCase() + part.slice(1)
        )
        .join("_");
}


// Co-op sessions and launch screens.
const kSessionTtlMs = 45000;
const kMaxPlayers = 4;

const sessions = new Map();

const kLobbyLaunchedTtlMs = 180000;
const lobbies = new Map();

const kAccountId = /^[0-9a-f]{32}$/;


function lobbyState(lobby, req) {
    const now = Date.now();

    const session = sessions.get(lobby.host);

    const host = (req.headers.host || "127.0.0.1")
        .replace(/:\d+$/, "");

    return {
        host: lobby.host,
        missionId: lobby.missionId,
        remainingMs: lobby.launchedAt
            ? 0
            : Math.max(0, lobby.endsAt - now),
        launched: !!lobby.launchedAt,
        players: 1 + lobby.members.size,
        address:
            session && now - session.at < kSessionTtlMs
                ? `${session.remote || host}:${session.port}`
                : "",
    };
}


function liveLobby(lobby) {
    const now = Date.now();

    if (lobby.launchedAt) {
        return now - lobby.launchedAt < kLobbyLaunchedTtlMs;
    }

    return now < lobby.endsAt + 5000;
}


module.exports = Object.assign((app, options = {}) => {

    // Reset the leave counter when the game reports a fresh session.
    app.post("/fortnite/api/game/v2/ot65/zone/start", (req, res) => {
        leavesSinceStart = 0;
        res.json({ ok: true });
    });

    // Optional socket used for the Atlas damage feed. The game server passes
    // its emit here; without it reporting simply stays silent.
    const emit =
        typeof options.emit === "function"
            ? options.emit
            : null;

    // Tutorial choice.
    app.post("/fortnite/api/game/v2/ot65/tutorial/:choice", (req, res) => {
        if (!isLocal(req)) {
            return res.status(403).json({ error: "local_only" });
        }

        if (req.params.choice !== "skip" &&
            req.params.choice !== "play") {
            return res.status(400).json({ error: "invalid_request" });
        }

        tutorial.setChoice(
            req,
            req.params.choice === "skip"
        );

        res.json({
            tutorial: req.params.choice,
        });
    });


    // Session announcement.
    app.post("/fortnite/api/game/v2/ot65/session", (req, res) => {
        if (!isLocal(req)) {
            return res.status(403).json({ error: "local_only" });
        }

        const {
            accountId,
            port,
            zone,
            players,
            closed
        } = req.body || {};

        if (!kAccountId.test(accountId || "")) {
            return res.status(400).json({ error: "invalid_request" });
        }

        if (closed) {
            sessions.delete(accountId);
            lobbies.delete(accountId);
        }
        else {
            sessions.set(accountId, {
                accountId,
                port: port || 7777,
                zone: zone || "",
                theaterId: worldInfo.missions.find(t => t.availableMissions?.some(m => m.missionGuid === zone))?.theaterId || lobbies.get(accountId)?.theaterId || sessions.get(accountId)?.theaterId || "",
                players: players || 1,
                at: Date.now(),
                remote: isLoopback(req)
                    ? ""
                    : clientIp(req),
            });
        }

        res.json({
            sessions: sessions.size,
        });
    });


    app.get("/fortnite/api/game/v2/ot65/region-access/:accountId", async (req,res) => {
        if (!isLocal(req) || !kAccountId.test(req.params.accountId || "")) return res.status(403).json({error:"invalid_request"});
        const profile = await ProfileModel.findOne({accountId:req.params.accountId,profileId:"profile0"});
        if (!profile) return res.status(404).json({error:"profile_not_found"});
        const maxRegion=regionAccess.maxRegion(profile);
        const structureNames=['Outpost_StormShield','Outpost_HarvestingOptimizer','Outpost_StorageVault','Outpost_CraftingTable','Outpost_Fabricator','Outpost_POST'];
        const mapState={};
        for (let n=1;n<=4;n++) {
            const saved=profile.stats?.attributes?.limbo_outposts?.[n] || {};
            const levels=structureNames.map((name,i)=>i===0?completedLevel(profile,n):Math.max(0,Math.floor(Number(saved[name])||0)));
            mapState[`outpost${n}Text`]=levels.join(' ');
        }
        res.json({maxRegion,maxRegionText:String(maxRegion),...mapState});
    });
    // Read-only local launcher check: a running backend must be restarted to change mode.
    app.get("/fortnite/api/game/v2/ot65/hero-recruitment-policy", (req,res) => {
        if (!isLoopback(req)) return res.status(403).end();
        res.json({version:57, ramirezRevision:5, policy:"restored-parts-unique-first-then-repeat", unlimitedRecruitment:true, reportConfigured:!!process.env.OT65_HERO_RENDER_REPORT, artsy61Pilot:process.env.OT65_ARTSY61_PILOT === "1", artsy61Ramirez:process.env.OT65_ARTSY61_RAMIREZ === "1"});
    });
    app.get("/fortnite/api/game/v2/ot65/permadeath", (req,res) => {
        if(!isLocal(req)) return res.status(403).json({error:"local_only"});
        return res.json({enabled:process.env.OT65_PERMADEATH !== "0"});
    });
    // A native outpost mission observed a completed defense leg. Never grant progress just for entering or deploying.
    app.post("/fortnite/api/game/v2/ot65/outpost/defense", async (req,res) => {
        if (!isLocal(req)) return res.status(403).json({error:"local_only"});
        const {accountId,theaterId,missionGuid,outpost,level}=req.body||{};
        const selected=worldInfo.missions.find(t=>t.theaterId===theaterId)?.availableMissions.find(m=>m.missionGuid===missionGuid);
        const real=Number((selected?.missionGenerator||'').match(/MissionGen_TheOutpost_PvE_0([1-4])(?:\.|$)/)?.[1])||0;
        if(!kAccountId.test(accountId||'') || !real || real!==outpost || regionAccess.regionOf(theaterId)!==real || !Number.isInteger(level) || level<1 || level>6) return res.status(400).json({error:"invalid_defense"});
        const profile=await ProfileModel.findOne({accountId,profileId:"profile0"});
        if(!profile) return res.status(404).json({error:"profile_not_found"});
        const prior=completedLevel(profile,real);
        if(level>prior) {
            if(level!==prior+1 || !quests.completeQuest(profile,`Quest.outpostquest_t${real}_l${level}`)) return res.status(409).json({error:"defense_not_active"});
        }
        const changed=syncCompletedOutposts(profile);
        if(level>prior || changed) {profile.markModified('items');profile.markModified('stats');await profile.save();}
        return res.json({defendedText:String(completedLevel(profile,real))});
    });
    // Play pressed.
    app.post("/fortnite/api/game/v2/ot65/lobby/play", async (req, res) => {
        const {
            accountId,
            missionId,
            theaterId,
            seconds,
            host: friend
        } = req.body || {};

        if (!kAccountId.test(accountId || "")) {
            return res.status(400).json({ error: "invalid_request" });
        }

        const region = regionAccess.regionOf(theaterId);
        const playerProfile = await ProfileModel.findOne({accountId,profileId:"profile0"});
        if (region > 1 && (!playerProfile || region > regionAccess.maxRegion(playerProfile))) return res.status(403).json({error:"region_locked"});
        if (process.env.OT65_PERMADEATH !== "0" && playerProfile && !Object.values(playerProfile.items).some(i=>i.templateId?.startsWith("Hero."))) return res.status(403).json({error:"recruit_hero_first"});
        for (const [key, lobby] of lobbies) {
            if (!liveLobby(lobby)) {
                lobbies.delete(key);
            }
        }

        for (const lobby of lobbies.values()) {
            lobby.members.delete(accountId);
        }

        lobbies.delete(accountId);

        const now = Date.now();

        const wanted = (host) => !friend || host === friend;
        const allowed = (id) => regionAccess.regionOf(id) <= (playerProfile ? regionAccess.maxRegion(playerProfile) : 1);

        const running = [...sessions.values()].find((s) =>
            now - s.at < kSessionTtlMs &&
            s.accountId !== accountId &&
            s.players < kMaxPlayers &&
            wanted(s.accountId) && allowed(s.theaterId) && (!theaterId || s.theaterId === theaterId)
        );

        const open = [...lobbies.values()].find((l) =>
            l.host !== accountId &&
            1 + l.members.size < kMaxPlayers &&
            wanted(l.host) && allowed(l.theaterId) && (!theaterId || l.theaterId === theaterId)
        );

        if (friend && !open && !running) {
            return res.json({ none: true });
        }

        if (open) {
            open.members.add(accountId);

            console.log(
                `[OT6.5] ${accountId} joined ${open.host}'s launch screen`
            );

            return res.json({
                joined: lobbyState(open, req),
            });
        }

        if (running) {
            const host = (req.headers.host || "127.0.0.1")
                .replace(/:\d+$/, "");

            return res.json({
                running: {
                    host: running.accountId,
                    address: `${running.remote || host}:${running.port}`,
                },
            });
        }

        const lobby = {
            host: accountId,
            missionId: missionId || "",
            theaterId: theaterId || "",
            members: new Set(),
            endsAt: now +
                (Math.min(Math.max(seconds || 60, 5), 300) * 1000),
            launchedAt: 0,
        };

        lobbies.set(accountId, lobby);

        console.log(
            `[OT6.5] ${accountId} opened a launch screen for mission ${lobby.missionId}`
        );

        res.json({
            opened: lobbyState(lobby, req),
        });
    });


    app.get("/fortnite/api/game/v2/ot65/lobby/:host", (req, res) => {
        const lobby = lobbies.get(req.params.host);

        if (!lobby || !liveLobby(lobby)) {
            return res.json({ closed: true });
        }

        res.json(lobbyState(lobby, req));
    });


    app.post("/fortnite/api/game/v2/ot65/lobby/:host/launch", (req, res) => {
        const lobby = lobbies.get(req.params.host);

        if (!lobby || !liveLobby(lobby)) {
            return res.json({ closed: true });
        }

        if (!lobby.launchedAt) {
            lobby.launchedAt = Date.now();

            console.log(
                `[OT6.5] ${req.params.host}'s launch screen launched`
            );
        }

        res.json(lobbyState(lobby, req));
    });


    app.post("/fortnite/api/game/v2/ot65/lobby/:host/leave", (req, res) => {
        const { accountId } = req.body || {};
        const lobby = lobbies.get(req.params.host);

        if (lobby &&
            accountId === lobby.host &&
            !lobby.launchedAt) {

            lobbies.delete(req.params.host);
        }
        else if (lobby) {
            lobby.members.delete(accountId);
        }

        res.json({ ok: true });
    });


    app.get("/fortnite/api/game/v2/ot65/joinable/:accountId", (req, res) => {
        const now = Date.now();

        const hosts = new Set();

        for (const lobby of lobbies.values()) {
            if (liveLobby(lobby) &&
                1 + lobby.members.size < kMaxPlayers) {
                hosts.add(lobby.host);
            }
        }

        for (const s of sessions.values()) {
            if (now - s.at < kSessionTtlMs &&
                s.players < kMaxPlayers) {
                hosts.add(s.accountId);
            }
        }

        hosts.delete(req.params.accountId);

        res.type("text/plain").send(
            [...hosts].join("\n") + "\n"
        );
    });


    app.get("/fortnite/api/game/v2/ot65/sessions", (req, res) => {
        const host = (req.headers.host || "127.0.0.1")
            .replace(/:\d+$/, "");

        const now = Date.now();

        const open = [...sessions.values()]
            .filter((s) =>
                now - s.at < kSessionTtlMs &&
                s.accountId !== req.query.accountId &&
                s.players < kMaxPlayers
            )
            .map((s) => ({
                accountId: s.accountId,
                address: `${s.remote || host}:${s.port}`,
                zone: s.zone,
                players: s.players,
            }));

        res.json(open);
    });


    // Atlas damage feed.
    //
    // The gameserver posts one entry per husk hit. Everything here is
    // best-effort: a malformed or half-known Atlas still produces an answer,
    // and nothing in this route can take the mission down.
    app.post("/fortnite/api/game/v2/ot65/atlas/damage", (req, res) => {
        if (!isLocal(req)) {
            return res.status(403).json({ error: "local_only" });
        }

        const {
            accountId,
            atlas,
            damage,
            causer
        } = req.body || {};

        if (!kAccountId.test(accountId || "")) {
            return res.status(400).json({ error: "invalid_request" });
        }

        // The actor arrives as a plain description; stamp the class so the
        // helpers can recognise it even when the body omits it.
        const actor = {
            ...(atlas && typeof atlas === "object" ? atlas : {}),
            className: "PlayerSpawnPlacementActor",
            assetPath:
                atlas?.assetPath ||
                atlas?.asset_path ||
                "/Game/Atlas/AtlasPlacement.AtlasPlacement",
        };

        const report = publishAtlasDamage(
            emit,
            accountId,
            actor,
            damage,
            causer
        );

        if (!report) {
            return res.status(400).json({ error: "unreportable" });
        }

        // `safe` tells the DLL hook whether it may run objective/UI updates
        // without touching a null objective record.
        res.json({
            ok: true,
            safe: report.atlas.ready,
            status: report.atlas.status,
            health: report.atlas.health,
            maxHealth: report.atlas.maxHealth,
            shield: report.atlas.shield,
            broke: report.damage.broke,
        });
    });


    // Long poll for the Atlas feed (used when there is no socket).
    app.get("/fortnite/api/game/v2/ot65/atlas/state", (req, res) => {
        if (!isLocal(req)) {
            return res.status(403).json({ error: "local_only" });
        }

        const accountId = String(req.query.accountId || "");

        if (!kAccountId.test(accountId)) {
            return res.status(400).json({ error: "invalid_request" });
        }

        res.json({
            ok: true,
            reported: kAtlasReports.size,
            throttled: [...kAtlasReports.entries()]
                .map(([id, at]) => ({
                    id: jsonSafe(id),
                    at,
                })),
        });
    });


    // Building costs.
    app.put("/fortnite/api/game/v2/ot65/zone/build", async (req, res) => {
        if (!isLocal(req)) {
            return res.status(403).json({ error: "local_only" });
        }

        const { accountId, placed } = req.body || {};

        if (!accountId || !Array.isArray(placed)) {
            return res.status(400).json({ error: "missing_fields" });
        }

        const profile = await ProfileModel.findOne({
            accountId,
            profileId: "profile0"
        });

        if (!profile) {
            return res.status(404).json({ error: "profile_not_found" });
        }

        const { debits, unpriced } = buildCosts.parseCosts(placed);

        if (!debits.length) {
            console.warn(
                `[OT6.5] ${accountId} placed unrecognized pieces`
            );

            return res.json({
                ok: true,
                charged: [],
                uncharged: true,
                unpriced,
            });
        }

        const changes = buildCosts.charge(profile, debits);

        if (!changes) {
            const needed = [...buildCosts.total(debits)]
                .map(([templateId, quantity]) =>
                    `${quantity} ${templateId}`
                );

            return res.json({
                ok: false,
                error: "insufficient_materials",
                needed,
            });
        }

        await profile.save();

        const charged = [...buildCosts.total(debits)]
            .map(([templateId, quantity]) =>
                `${quantity} ${templateId}`
            );

        console.log(
            `[OT6.5] ${accountId} placed ${placed.length} piece(s), paid ${charged.join(", ")}`
        );

        res.json({
            ok: true,
            charged,
            chargedShape: true,
            ...(unpriced.length
                ? { unpriced, uncharged: true }
                : {}),
        });
    });


    // Explicit offline grant, used by the native real-money UI interception. Never invokes a payment service.
    const debugInFlight = new Set();
    app.post("/fortnite/api/game/v2/ot65/debug-vbucks/:accountId", async (req,res)=>{
        const debug=require("../util/debugCurrency"),account=req.params.accountId==="active"?require("../util/localSession").active(req):req.params.accountId;
        if(!debug.enabled(req)||!kAccountId.test(account||''))return res.status(403).json({error:'local_debug_only'});
        const id=typeof req.body?.offerId==='string'?req.body.offerId.toLowerCase():'';
        const offer=debug.packs(require("../../common/catalog.json"),req).find(o=>o.offerId.toLowerCase()===id&&/\(Local debug\)$/.test(o.title));
        if(!offer)return res.status(400).json({error:'unknown_offer'});
        if(debugInFlight.has(account))return res.status(409).json({error:'purchase_pending'});
        debugInFlight.add(account);
        try{const p=await ProfileModel.findOne({accountId:account,profileId:'profile0'});if(!p)return res.status(404).json({error:'unknown_account'});
            const w=new ProfileWrapper(p);const grant=offer.itemGrants[0];w.addQuantity(grant.templateId,grant.quantity,[]);await p.save();
            console.log(`[OT65] local debug currency grant ${grant.quantity} account=${account}`);return res.json({success:true,quantity:grant.quantity,balance:w.getMtx()});
        }catch(e){console.error('[OT65] local debug grant failed',e);return res.status(500).json({error:'grant_failed'});}finally{debugInFlight.delete(account);}
    });
    // Read-only appearance map for the local frontend exhibit. Never re-roll or modify a profile.
    app.get("/fortnite/api/game/v2/ot65/hero-variants/:accountId", async (req,res)=>{
        const account=req.params.accountId==="active"?require("../util/localSession").active(req):req.params.accountId;
        if(!isLoopback(req)||!kAccountId.test(account||''))return res.status(403).end();
        const p=await ProfileModel.findOne({accountId:account,profileId:'profile0'});
        if(!p)return res.status(404).end();
        if(process.env.OT65_USE_LEGACY_HERO_EXCLUSIONS === "1") screenshot50.learn(p.items);
        const lines=[];const names=new Map();
        const roster=Object.values(p.items||{}).filter(h=>/^Hero\./i.test(h.templateId||'')).length;
        lines.push(`@roster50 ${roster}`);
        lines.push(`@classes50 ${require("../util/heroSlots47").availableClassMask(p.items)}`);
        for(const h of Object.values(p.items||{}))if(/^Hero\./i.test(h.templateId||'')&&typeof h.attributes?.hero_name==='string')names.set(h.attributes.hero_name,(names.get(h.attributes.hero_name)||0)+1);
        for(const [id,h] of Object.entries(p.items||{}))if(/^[a-zA-Z0-9-]{1,64}$/.test(id)&&/^Hero\./i.test(h.templateId||'')){
            const appearance=heroVariants.valid(h.templateId,h.attributes?.gender,h.attributes?.ot65_variant)?h.attributes.ot65_variant:"default";
            lines.push(`${id} ${appearance}`);
            const name=h.attributes.hero_name;if(typeof name==='string'&&name.length<=128&&names.get(name)===1)lines.push(`name:${Buffer.from(name,'utf8').toString('hex')} ${appearance}`);
        }
        const fallen = p.stats?.attributes?.ot65_fallen_hero;
        if(fallen && !fallen.acknowledged && /^[a-zA-Z0-9-]{1,64}$/.test(fallen.id) && typeof fallen.name==='string') lines.push(`@fallen52 ${fallen.id}:${Buffer.from(fallen.name.slice(0,128),'utf8').toString('hex')}`);
        const emote = heroEmotes49.peek(account);
        if (emote) lines.push(`@emote49 ${emote.token}:${emote.kind}`);
        res.type('text/plain').send(lines.join('\n'));
    });
    // Independent frontend death polling: not tied to hero exhibit/preview updates.
    app.get("/fortnite/api/game/v2/ot65/fallen-notice/:accountId", async (req,res)=>{
        const account=req.params.accountId==="active"?require("../util/localSession").active(req):req.params.accountId;
        if(!isLoopback(req)||!kAccountId.test(account||''))return res.status(403).end();
        const p=await ProfileModel.findOne({accountId:account,profileId:'profile0'});
        if(!p)return res.status(404).end();
        const fallen=p.stats?.attributes?.ot65_fallen_hero;
        const pending=fallen&&!fallen.acknowledged&&/^[a-zA-Z0-9-]{1,64}$/.test(fallen.id)&&typeof fallen.name==='string';
        return res.type('text/plain').send(pending?`${fallen.id}:${Buffer.from(fallen.name.slice(0,128),'utf8').toString('hex')}`:'');
    });
    // Acknowledge only the exact pending death, never clear a newer death.
    app.post("/fortnite/api/game/v2/ot65/fallen-ack/:accountId", async (req,res)=>{
        const account=req.params.accountId==="active"?require("../util/localSession").active(req):req.params.accountId;
        const id=req.body?.id;
        if(!isLoopback(req)||!kAccountId.test(account||''))return res.status(403).end();
        if(typeof id!=="string"||!/^[a-zA-Z0-9-]{1,64}$/.test(id))return res.status(400).json({error:"invalid_death_id"});
        const p=await ProfileModel.findOne({accountId:account,profileId:'profile0'});
        if(!p)return res.status(404).end();
        const pending=p.stats?.attributes?.ot65_fallen_hero;
        if(!pending||pending.id!==id)return res.status(409).json({error:"death_notice_changed"});
        if(!pending.acknowledged){new ProfileWrapper(p).updateStat("ot65_fallen_hero",{...pending,acknowledged:true},[]);await p.save();}
        return res.json({ok:true});
    });
    // Player loadout.
    app.get("/fortnite/api/game/v2/ot65/loadout/:accountId", async (req, res) => {
        if (!isLocal(req)) {
            return res.status(403).json({ error: "local_only" });
        }

        const accountId = req.params.accountId;

        const profile = await ProfileModel.findOne({
            accountId,
            profileId: "profile0"
        });

        if (!profile) {
            return res.status(404).json({ error: "profile_not_found" });
        }

        const shieldReconciled = syncCompletedOutposts(profile);
        if (syncStructureQuests(profile) || shieldReconciled) await profile.save();
        const stats = profile.stats.attributes;
        const hero = profile.items[stats.defaultHeroId];

        const lines = ["stock_schema 5"];

        const backpackProfile = await ProfileModel.findOne({
            accountId,
            profileId: "theater0"
        });

        const backpackItems = Object.values(
            backpackProfile?.items || {}
        );
        // Recover stock once for existing Update 3 accounts; never refill a spent stack later.
        const changedStarterStock = starter.ensureStarterStock(profile, backpackProfile);
        const changedStarterRecipes = starter.ensureAmmoSchematics(profile);
        if (changedStarterStock || changedStarterRecipes) await profile.save();


        if (hero && hero.templateId.startsWith("Hero.")) {
            const a = hero.attributes || {};

            lines.push(`hero ${heroAssetOf(hero.templateId)}`);
            if (process.env.OT65_PERMADEATH !== "0" && /^[a-zA-Z0-9-]{1,64}$/.test(stats.defaultHeroId)) lines.push(`permadeath_hero ${stats.defaultHeroId}`);
            lines.push(`gender ${heroVariants.normalizeGender(a.gender) || 1}`);
            lines.push(`hero_pitch ${require("../util/heroVoice52").pitchFor(hero,stats.defaultHeroId)}`);
            if(heroVariants.valid(hero.templateId,a.gender,a.ot65_variant))lines.push(`hero_variant ${a.ot65_variant}`);
            lines.push(`level ${a.level || 1}`);

            lines.push(
                `points ${[
                    a.Primary_Trait_Abilities,
                    a.Secondary_Trait_Alpha_Abilities,
                    a.Secondary_Trait_Beta_Abilities,
                    a.Secondary_Trait_Gamma_Abilities,
                    a.Secondary_Trait_Delta_Abilities
                ].map((n) => n || 0).join(" ")}`
            );
        }

        const outpostLevels = stats.limbo_outposts?.[1] || {};
        const optimizer = Number(outpostLevels.Outpost_HarvestingOptimizer) || 0;
        lines.push(`harvest ${Math.min(kMaxHarvestTier, Math.max(0, optimizer))}`);

        // Materials, ingredients and profile ammunition.
        const zoneAssets = new Map();

        for (const name of kZoneResources) {
            const resource = getItem(`Resource.${name}`);

            if (resource?.Name) {
                zoneAssets.set(name, {
                    templateId: resource.templateId,
                    asset: resource.Name,
                });
            }
        }

        const profileAmmo = new Set();

        for (const item of Object.values(profile.items || {})) {
            const [rawType, rawName] = String(item.templateId).split(".");
            const type = Object.keys(kZoneItemFolders).find(t => t.toLowerCase() === rawType.toLowerCase());
            const name = rawName?.toLowerCase();

            const folder = kZoneItemFolders[type];

            if (!folder || !name) continue;

            if (type === "Resource") continue;

            if (type === "Ingredient" &&
                !name.startsWith("ingredient_") && name !== "outpostupgrade_stormshieldamplifier") {
                continue;
            }

            const asset = type === "Ammo" ? ammoAsset(item.templateId) : getItem(item.templateId)?.Name;

            const count = Math.max(0, Math.trunc(Number(item.quantity) || 0));

            if (type === "Ammo") {
                profileAmmo.add(
                    String(item.templateId).toLowerCase()
                );
            }

            if (asset && count >= 0) {
                lines.push(
                    `item ${folder}/${asset}.${asset} ${count}`
                );
            }
        }

        // Legacy ammo compatibility:
        // Older versions saved ammunition in theater0 instead of profile0.
        // Prefer profile0 whenever the same ammo type already exists.
        for (const item of backpackItems) {
            const template = String(item.templateId || "");

            if (!template.toLowerCase().startsWith("ammo.")) {
                continue;
            }

            if (profileAmmo.has(template.toLowerCase())) {
                continue;
            }

            const asset =
                ammoAsset(template);

            const count = Math.max(0, Math.trunc(Number(item.quantity) || 0));

            if (asset && count > 0) {
                lines.push(
                    `item /Game/Weapons/AmmoItemData/${asset}.${asset} ${count}`
                );
            }
        }

        // Retire old mission-only BluGlo balances from Update 3. No new stack is issued.
        const bluTemplate = kBluGloTemplate.replace(":", ".").toLowerCase();
        let removedBlu = false;
        for (const [id, item] of Object.entries(profile.items || {})) {
            if (String(item.templateId).toLowerCase().replace(":", ".") !== bluTemplate) continue;
            delete profile.items[id]; removedBlu = true;
        }
        if (removedBlu) { profile.markModified("items"); await profile.save(); }

        // Wood, stone and metal.
        const startingStock = [];

        for (const [name, resource] of zoneAssets) {
            const count = Object.values(profile.items)
                .filter(item => String(item.templateId).toLowerCase() === resource.templateId.toLowerCase())
                .reduce((sum,item) => sum + Math.max(0, Math.trunc(Number(item.quantity) || 0)), 0);

            lines.push(
                `item ${kZoneItemFolders.Resource}/${resource.asset}.${resource.asset} ${count}`
            );

            startingStock.push(
                `${name.replace("itemdata", "")} ${count}`
            );
        }

        console.log(
            `[OT6.5] ${accountId} loadout materials: ${startingStock.join(", ")}`
        );

        // Schematics.
        for (const [id, item] of Object.entries(profile.items)) {
            if (String(item.templateId).startsWith("Schematic.")) {
                lines.push(
                    `schematic ${id} ${item.templateId.slice("Schematic.".length)} ${Number.isSafeInteger(item.attributes?.level) && item.attributes.level > 0 && item.attributes.level <= 1000 ? item.attributes.level : 1}`
                );
            }
        }

        // A selected gadget belongs to its original slot; an explicit empty account loadout clears old hero selections.
        const gadgetFields = require('../util/gadgets');
        const selection = (gadgetFields.pick(stats.mode_loadouts) || gadgetFields.pick(hero?.attributes?.mode_loadouts))?.selectedGadgets || [];
        const used = new Set();
        for (let slot = 0; slot < Math.min(2, selection.length); ++slot) {
            const gadget = selection[slot];
            let name = gadgetFields.nameOf(gadget);
            if (typeof name !== 'string' || name.length > 256) continue;
            if (profile.items[name]) name = profile.items[name].templateId;
            const def = getItem(name);
            if (def && !/^Gadget[.:]/i.test(def.templateId || '')) continue;
            name = def?.Name || (name.startsWith('/Game/') ? name : name.split(/[.:/]/).pop());
            if (!/^(?:G_|Gadget_|Kit_|\/Game\/)[A-Za-z0-9_./-]+$/i.test(name) && !/^(?:AdrenalineRush|AirStrike|Banner|Teleporter|SlowField|Proximity_?Mines|SupplyDrop|Bot_?Turret)$/i.test(name)) continue;
            if (used.has(name.toLowerCase())) continue;
            used.add(name.toLowerCase());
            lines.push(`gadget_slot ${slot} ${name}`);
            console.log(`[OT6.5] loadout gadget slot ${slot}: ${name}`);
        }

        // Outpost structures and Storm Shield levels.
        const outposts = stats.limbo_outposts || {};

        for (let n = 1; n <= 4; n++) {
            const levels = {
                ...(outposts[n] || {})
            };

            const won = completedLevel(profile,n);
            lines.push(`defended ${n} ${won}`);
            lines.push(`installed ${n} ${Number(stats.limbo_outpost_installed?.[n]) || 0}`);
            lines.push(`active_defense ${n} ${activeDefense(profile,n)}`);

            levels.Outpost_StormShield = Math.max(
                Number(levels.Outpost_StormShield) || 0,
                won
            );

            for (const [asset, level] of Object.entries(levels)) {
                if (Number(level) > 0) {
                    lines.push(
                        `structure ${n} ${asset} ${Number(level)}`
                    );
                }
            }
        }

        if (backpackProfile) {
            lines.push("build_schema 1");
            const layouts=backpackProfile.stats?.attributes?.limbo_outpost_builds || {};
            for(let n=1;n<=4;n++) for(const e of layouts[n] || [])
                lines.push(`build ${n} ${e.path} ${e.position.join(' ')} ${e.rotation.join(' ')} ${e.mirrored?1:0}`);
            lines.push("storage_schema 1");
            const vaults=backpackProfile.stats?.attributes?.limbo_outpost_storage || {};
            for(let n=1;n<=4;n++) for(const entry of vaults[n] || [])
                lines.push(`storage ${n} ${entry.path} ${entry.count} ${entry.durability ?? -1} ${entry.level ?? 1} ${entry.loadedAmmo ?? 0}`);
        }
        // An explicitly empty saved inventory must not be re-seeded with starter weapons/ammo.
        if (backpackProfile?.stats?.attributes?.limbo_backpack_saved || backpackItems.length) {
            lines.push("backpack_saved 1");
        }
        // Persistent backpack equipment.
        for (const item of backpackItems) {
            if (isTemporaryStock(item)) continue;

            const a = item.attributes || {};

            if (a.asset_path && item.quantity > 0) {
                lines.push(
                    `backpack ${a.asset_path} ${item.quantity} ${a.quickbar_slot ?? -1} ${Number.isFinite(a.durability) && a.durability > 0 ? a.durability : -1} ${Number.isSafeInteger(a.level) && a.level >= 0 && a.level <= 1000 ? a.level : 1} ${Number.isSafeInteger(a.loadedAmmo) && a.loadedAmmo >= 0 && a.loadedAmmo <= 1000000 ? a.loadedAmmo : -1}`
                );
            }
        }

        // Multiple profile stacks for one definition must not produce multiple native baselines.
        const stock = new Map();
        const other = [];
        for (const line of lines) {
            const match = /^item (\S+) (\d+)$/.exec(line);
            if (!match) { other.push(line); continue; }
            const [, path, raw] = match;
            const key = path.toLowerCase();
            const previous = stock.get(key);
            stock.set(key, {path: previous?.path || path, count: (previous?.count || 0) + Number(raw)});
        }
        stock.delete(kBluGloWorldItem.toLowerCase());
        res.type("text/plain").send(
            [...other, ...Array.from(stock.values()).flatMap(({path,count}) => {
                const carry = Math.min(kMaxZoneStack,count);
                return [`item ${path} ${carry}`, ...(count > carry ? [`reserve ${path} ${count-carry}`] : [])];
            })].join("\n") + "\n"
        );
    });


    // Leaving a zone.
    //
    // Body:
    // {
    //   accountId,
    //   backpack: [{ path, count, slot }],
    //   materials: [{ path, delta }]
    // }
    app.post("/fortnite/api/game/v2/ot65/zone/leave", async (req, res) => {
        if (!isLocal(req)) {
            return res.status(403).json({ error: "local_only" });
        }

        if ((Array.isArray(req.body?.backpack) &&
                req.body.backpack.length > kMaxReportEntries) ||
            (Array.isArray(req.body?.materials) &&
                req.body.materials.length > kMaxReportEntries) ||
            (Array.isArray(req.body?.materialCounts) &&
                req.body.materialCounts.length > kMaxReportEntries)) {

            return res.status(413).json({ error: "report_too_large" });
        }

        if (req.body?.zoneResources !== undefined &&
            (!Array.isArray(req.body.zoneResources) ||
                req.body.zoneResources.length > kMaxReportEntries)) {

            return res.status(400).json({ error: "invalid_zone_resources" });
        }

        const {
            accountId,
            backpack = [],
            materials = [],
            materialCounts,
            preserveBackpack = false,
            deathHeroId, voidDeath = false, amplifierInstall: installedAmplifier, storageVault, outpostBuilds
        } = req.body || {};

        if (!kAccountId.test(accountId || "") ||
            !Array.isArray(backpack) ||
            !Array.isArray(materials) || typeof preserveBackpack !== "boolean" ||
            (preserveBackpack && backpack.length !== 0) ||
            (materialCounts !== undefined && (!Array.isArray(materialCounts) || materials.length !== 0))) {
            return res.status(400).json({
                error: "invalid_inventory_report"
            });
        }

        if (typeof voidDeath !== "boolean" || (voidDeath && !deathHeroId)) return res.status(400).json({error:"invalid_void_death_report"});
        if (deathHeroId !== undefined && (process.env.OT65_PERMADEATH === "0" || !/^[a-zA-Z0-9-]{1,64}$/.test(deathHeroId) || preserveBackpack || !Array.isArray(materialCounts)))
            return res.status(400).json({error:"invalid_death_report"});

        for (const entry of backpack) {
            if (!entry ||
                typeof entry.path !== "string" ||
                !entry.path.startsWith("/Game/") ||
                !Number.isSafeInteger(entry.count) ||
                entry.count <= 0 ||
                entry.count > 1000000 ||
                (entry.level !== undefined && (!Number.isSafeInteger(entry.level) || entry.level < 0 || entry.level > 1000)) ||
                (entry.loadedAmmo !== undefined && (!Number.isSafeInteger(entry.loadedAmmo) || entry.loadedAmmo < -1 || entry.loadedAmmo > 1000000)) ||
                (entry.durability !== undefined && (!Number.isFinite(entry.durability) || entry.durability < -1 || entry.durability > 1000000))) {

                return res.status(400).json({
                    error: "invalid_backpack_entry"
                });
            }
        }

        const deltaByTemplate = new Map();

        for (const entry of materials) {
            if (!entry ||
                typeof entry.path !== "string" ||
                !Number.isSafeInteger(entry.delta) ||
                Math.abs(entry.delta) > 1000000) {

                return res.status(400).json({
                    error: "invalid_material_entry"
                });
            }

            const templateId =
                materialTemplateIdOfPath(entry.path);

            if (!templateId) {
                return res.status(400).json({
                    error: "unsupported_material_path",
                    path: entry.path
                });
            }

            deltaByTemplate.set(
                templateId,
                (deltaByTemplate.get(templateId) || 0) +
                entry.delta
            );
        }

        const snapshot = new Map();
        for (const entry of materialCounts || []) {
            const templateId = materialTemplateIdOfPath(entry?.path);
            if (templateId?.toLowerCase() === kBluGloTemplate.replace(":", ".").toLowerCase()) continue;
            const type = templateId?.split(".")[0];
            const name = templateId?.split(".")[1];
            // Only known campaign stock, not account currencies or arbitrary paths.
            const asset = type === "Ammo" ? ammoAsset(templateId) : getItem(templateId)?.Name;
            const folder = kZoneItemFolders[type];
            const validPath = asset && folder && `${folder}/${asset}.${asset}`.toLowerCase() === entry.path.toLowerCase();
            if (!validPath || (type === "Resource" && !kZoneResources.has(name)) ||
                !Number.isSafeInteger(entry.count) || entry.count < 0 || entry.count > 2147483647 || snapshot.has(templateId)) {
                return res.status(400).json({error: "invalid_material_snapshot", path: entry?.path});
            }
            snapshot.set(templateId, entry.count);
        }

        const profile = await ProfileModel.findOne({
            accountId,
            profileId: "profile0"
        });

        if (!profile) {
            return res.status(404).json({
                error: "profile_not_found"
            });
        }

        const theater = await ProfileModel.findOne({
            accountId,
            profileId: "theater0"
        });

        if (deathHeroId && !profile.items[deathHeroId]) return res.json({ok:true,alreadyRemoved:true});
        if (deathHeroId && !profile.items[deathHeroId]?.templateId?.startsWith("Hero.")) return res.status(400).json({error:"invalid_death_hero"});
        if (!theater && (backpack.length > 0 || deathHeroId)) {
            return res.status(404).json({
                error: "theater_profile_not_found"
            });
        }

        if (outpostBuilds !== undefined) {
            const {outpost:n,theaterId,missionGuid,pieces}=outpostBuilds || {};
            const selected=worldInfo.missions.find(t=>t.theaterId===theaterId)?.availableMissions.find(m=>m.missionGuid===missionGuid);
            const real=Number((selected?.missionGenerator||'').match(/MissionGen_TheOutpost_PvE_0([1-4])(?:\.|$)/)?.[1])||0;
            if(!theater || preserveBackpack || (deathHeroId && !voidDeath) || !Array.isArray(materialCounts) || !real || real!==n || regionAccess.regionOf(theaterId)!==real || !Array.isArray(pieces) || pieces.length>1024)
                return res.status(400).json({error:'invalid_outpost_build_report'});
            const vec=(a,max)=>Array.isArray(a)&&a.length===3&&a.every(x=>Number.isFinite(x)&&Math.abs(x)<=max);
            for(const e of pieces) if(!e || typeof e.path!=='string' || !/^\/Game\/Building\/ActorBlueprints\/Player\/[A-Za-z0-9_./-]{1,400}\.[A-Za-z0-9_]+_C$/.test(e.path) || !vec(e.position,2000000) || !vec(e.rotation,3600) || typeof e.mirrored!=='boolean')
                return res.status(400).json({error:'invalid_outpost_build_piece'});
        }
        if (storageVault !== undefined) {
            const {outpost:n,theaterId,missionGuid,items}=storageVault || {};
            const selected=worldInfo.missions.find(t=>t.theaterId===theaterId)?.availableMissions.find(m=>m.missionGuid===missionGuid);
            const real=Number((selected?.missionGenerator||'').match(/MissionGen_TheOutpost_PvE_0([1-4])(?:\.|$)/)?.[1])||0;
            if(!theater || preserveBackpack || (deathHeroId && !voidDeath) || !Array.isArray(materialCounts) || !real || real!==n || regionAccess.regionOf(theaterId)!==real || !Array.isArray(items) || items.length>1000)
                return res.status(400).json({error:'invalid_storage_report'});
            if(items.length && !(Number(profile.stats?.attributes?.limbo_outposts?.[n]?.Outpost_StorageVault)>0)) return res.status(409).json({error:'storage_not_built'});
            for(const e of items) {
                if(!e || typeof e.path!=='string' || !/^\/Game\/[A-Za-z0-9_./-]{1,512}$/.test(e.path) || /bluglo|pickaxe|outpostupgrade|gadget|edittool|neverpersist/i.test(e.path) || !Number.isSafeInteger(e.count) || e.count<=0 || e.count>1000000 || (e.durability!==undefined && (!Number.isFinite(e.durability)||e.durability< -1||e.durability>1000000)) || (e.level!==undefined && (!Number.isSafeInteger(e.level)||e.level< -1||e.level>1000)) || (e.loadedAmmo!==undefined && (!Number.isSafeInteger(e.loadedAmmo)||e.loadedAmmo< -1||e.loadedAmmo>1000000)))
                    return res.status(400).json({error:'invalid_storage_item'});
            }
        }
        let newAmplifier = false;
        if (installedAmplifier !== undefined) {
            const {outpost:n,level,theaterId,missionGuid} = installedAmplifier || {};
            const selected=worldInfo.missions.find(t=>t.theaterId===theaterId)?.availableMissions.find(m=>m.missionGuid===missionGuid);
            const real=Number((selected?.missionGenerator||'').match(/MissionGen_TheOutpost_PvE_0([1-4])(?:\.|$)/)?.[1])||0;
            if (!real || n!==real || regionAccess.regionOf(theaterId)!==real || !Number.isInteger(level) || level<2 || level>6 || !snapshot.has('Ingredient.outpostupgrade_stormshieldamplifier'))
                return res.status(400).json({error:'invalid_amplifier_install'});
            const status=amplifierInstall(profile,n,level);
            if (status==='invalid') return res.status(409).json({error:'amplifier_defense_not_active'});
            newAmplifier=status==='new';
        }
        const wrapper = new ProfileWrapper(profile);

        // Migrate old ammunition saved in theater0 into profile0.
        // This migration is only needed when profile0 has no positive
        // quantity of the same ammo type.
        const legacyAmmo = Object.values(theater?.items || {})
            .filter((item) =>
                String(item.templateId || "")
                    .toLowerCase()
                    .startsWith("ammo.")
            );

        const legacyAmmoByTemplate = new Map();

        for (const item of legacyAmmo) {
            const templateId = String(item.templateId);

            legacyAmmoByTemplate.set(
                templateId,
                (legacyAmmoByTemplate.get(templateId) || 0) +
                Math.max(0, Number(item.quantity) || 0)
            );
        }

        // Available stock per template, including legacy ammunition migration.
        const availableByTemplate = new Map();

        for (const item of Object.values(profile.items || {})) {
            const key = String(item.templateId || "").toLowerCase();

            availableByTemplate.set(
                key,
                (availableByTemplate.get(key) || 0) +
                Math.max(0, Number(item.quantity) || 0)
            );
        }

        const migrateAmmo = [];

        for (const [templateId, quantity] of legacyAmmoByTemplate) {
            if (quantity <= 0) continue;

            const key = templateId.toLowerCase();
            const existing = availableByTemplate.has(key);

            if (!existing) {
                migrateAmmo.push({
                    templateId,
                    quantity,
                });

                availableByTemplate.set(key, quantity);
            }
        }

        // Snapshots are safe to repeat after a failed HTTP response; never add the same inventory twice.
        // One active zone per account is assumed (same as the original backpack replacement route).
        for (const [templateId, count] of snapshot) {
            deltaByTemplate.set(templateId, count - (availableByTemplate.get(templateId.toLowerCase()) || 0));
        }

        // Ignore legacy mission-local BluGlo deltas. They must not resurrect the old starting grant.
        for (const templateId of deltaByTemplate.keys()) {
            if (templateId.toLowerCase() === kBluGloTemplate.replace(":", ".").toLowerCase()) deltaByTemplate.delete(templateId);
        }

        // Validate every negative delta before changing anything.
        for (const [templateId, delta] of deltaByTemplate) {
            if (delta >= 0) continue;

            const available =
                availableByTemplate.get(templateId.toLowerCase()) || 0;

            if (available < Math.abs(delta)) {
                return res.status(409).json({
                    error: "insufficient_materials",
                    templateId,
                    required: Math.abs(delta),
                    available,
                });
            }
        }

        // Migrate the older ammo stacks.
        for (const entry of migrateAmmo) {
            wrapper.addQuantity(
                entry.templateId,
                entry.quantity
            );
        }

        const changed = [];

        // Apply validated material and ammo changes.
        for (const [templateId, delta] of deltaByTemplate) {
            if (!delta) continue;

            if (delta > 0) {
                wrapper.addQuantity(templateId, delta);
            }
            else {
                let remaining = Math.abs(delta);

                const stacks = Object.entries(profile.items)
                    .filter(([, item]) =>
                        String(item.templateId || "").toLowerCase() ===
                        templateId.toLowerCase()
                    );

                for (const [itemId, item] of stacks) {
                    if (!remaining) break;

                    const current = Math.max(
                        0,
                        Number(item.quantity) || 0
                    );

                    const taken = Math.min(
                        current,
                        remaining
                    );

                    remaining -= taken;

                    if (current - taken <= 0) {
                        if (snapshot.has(templateId) && templateId.startsWith("Ammo.")) item.quantity = 0;
                        else delete profile.items[itemId];
                    }
                    else {
                        item.quantity = current - taken;
                    }

                    profile.markModified(`items.${itemId}`);
                }

                if (remaining > 0) {
                    // This should be impossible after preflight validation.
                    throw new Error(
                        `Material underflow for ${templateId}`
                    );
                }
            }

            changed.push(
                `${templateId} ${delta > 0 ? "+" : ""}${delta}`
            );
        }

        const zoneResources = req.body.zoneResources;

        if (zoneResources) {
            buildCosts.syncZoneStock(
                profile,
                zoneResources
            );
        }

        // Replace the previous zone backpack. Reuse the existing item id when
        // the same path sits in the same slot, so a leave that changes nothing
        // keeps the same key set and the document shape stays flat.
        if (theater && !preserveBackpack) {
            const rebuilt = {};

            const previousByKey = new Map();

            for (const [itemId, item] of Object.entries(theater.items || {})) {
                const key =
                    `${item?.attributes?.asset_path}#${item?.attributes?.quickbar_slot ?? -1}`;

                if (!previousByKey.has(key)) previousByKey.set(key, []);
                previousByKey.get(key).push(itemId);
            }

            for (const entry of backpack) {
                if (isTemporaryStock({templateId:templateIdOfPath(entry.path),attributes:{asset_path:entry.path}})) continue;
                const key = `${entry.path}#${entry.slot ?? -1}`;

                const itemId =
                    previousByKey.get(key)?.shift() || crypto.randomUUID();

                rebuilt[itemId] = {
                    templateId: templateIdOfPath(entry.path),
                    attributes: {
                        asset_path: entry.path,
                        quickbar_slot: entry.slot ?? -1,
                        level: entry.level ?? theater.items?.[itemId]?.attributes?.level ?? 1,
                        loadedAmmo: entry.loadedAmmo >= 0 ? entry.loadedAmmo : (theater.items?.[itemId]?.attributes?.loadedAmmo ?? 0),
                        item_seen: true,
                        ...((Number.isFinite(entry.durability) && entry.durability > 0)
                            ? {durability:entry.durability}
                            : (Number.isFinite(theater.items?.[itemId]?.attributes?.durability) && theater.items[itemId].attributes.durability > 0 ? {durability:theater.items[itemId].attributes.durability} : {})),
                    },
                    quantity: entry.count,
                };
            }

            theater.items = rebuilt;
            theater.stats = theater.stats || {attributes: {}};
            theater.stats.attributes = theater.stats.attributes || {};
            theater.stats.attributes.limbo_backpack_saved = true;
            if(outpostBuilds !== undefined) {
                const layouts=theater.stats.attributes.limbo_outpost_builds || {};
                theater.stats.attributes.limbo_outpost_builds={...layouts,[outpostBuilds.outpost]:outpostBuilds.pieces.map(e=>({path:e.path,position:e.position.slice(),rotation:e.rotation.slice(),mirrored:e.mirrored}))};
            }
            if(storageVault !== undefined) {
                const vaults=theater.stats.attributes.limbo_outpost_storage || {};
                theater.stats.attributes.limbo_outpost_storage={...vaults,[storageVault.outpost]:storageVault.items.map(e=>({path:e.path,count:e.count,durability:e.durability??-1,level:e.level??1,loadedAmmo:e.loadedAmmo??0}))};
            }
            theater.markModified("stats");
            theater.markModified("items");
        }

        if (deathHeroId) {
            const fallenName=profile.items[deathHeroId]?.attributes?.hero_name;
            wrapper.updateStat("ot65_fallen_hero",{id:deathHeroId,name:typeof fallenName==='string'&&fallenName.trim()?fallenName.slice(0,128):"Your hero"},[]);
            wrapper.deleteItem(deathHeroId, []);
            if (profile.stats.attributes.defaultHeroId === deathHeroId) {
                const next = Object.keys(profile.items).find(id => profile.items[id]?.templateId?.startsWith("Hero.")) || "";
                wrapper.updateStat("defaultHeroId", next, []);
            }
            profile.rvn += 1; profile.commandRevision += 1;
        }
        if (newAmplifier) {
            recordAmplifier(profile,installedAmplifier.outpost,installedAmplifier.level);
            profile.rvn += 1; profile.commandRevision += 1;
        }
        const profileDirty =
            Boolean(newAmplifier || deathHeroId || changed.length ||
                migrateAmmo.length ||
                zoneResources);

        if (profileDirty) {
            // markModified at the leaves only; marking "items" repeatedly
            // makes mongoose walk the whole subdocument every save.
            if (changed.length || migrateAmmo.length) {
                profile.markModified("items");
            }

            if (zoneResources) {
                profile.markModified("stats");
            }
        }

        // One round-trip for both documents instead of two serial awaits.
        if (deathHeroId) { // save the backpack first; a failed write must not delete the hero
            await theater.save();
            await profile.save();
        } else await Promise.all([
            theater && !preserveBackpack ? theater.save() : null,
            profileDirty ? profile.save() : null,
        ].filter(Boolean));

        leavesSinceStart += 1;
        const recycle = leavesSinceStart >= kMaxLeavesPerProcess;

        console.log(
            `[OT6.5] ${accountId} left a zone: backpack ${backpack.length} item(s), materials ${changed.join(", ") || "unchanged"}${recycle ? " -- recycle hint" : ""}`
        );

        res.json({
            ok: true,
            backpack: backpack.length,
            materials: changed,
            migratedAmmo: migrateAmmo.length,
            recycle,
        });
    });


    // Outpost structure upgrade.
    app.post("/fortnite/api/game/v2/ot65/outpost/upgrade", async (req, res) => {
        if (!isLocal(req)) {
            return res.status(403).json({ error: "local_only" });
        }

        const {
            accountId,
            outpost,
            structure,
            level,
            accountItems
        } = req.body || {};

        const outpostNumber = Number(outpost);
        const nextLevel = Number(level);

        if (!kAccountId.test(accountId || "") ||
            !Number.isSafeInteger(outpostNumber) ||
            outpostNumber < 1 ||
            outpostNumber > 4 ||
            !/^Outpost_[A-Za-z]+$/.test(structure || "") ||
            !Number.isSafeInteger(nextLevel) ||
            nextLevel < 1 ||
            (accountItems !== undefined &&
                !Array.isArray(accountItems))) {

            return res.status(400).json({
                error: "invalid_upgrade"
            });
        }

        const profile = await ProfileModel.findOne({
            accountId,
            profileId: "profile0"
        });

        if (!profile) {
            return res.status(404).json({
                error: "profile_not_found"
            });
        }

        const stats = profile.stats.attributes;

        const currentLevels =
            stats.limbo_outposts?.[outpostNumber] || {};

        const currentLevel =
            Number(currentLevels[structure]) || 0;

        if (nextLevel !== currentLevel + 1) {
            return res.status(409).json({
                error: "upgrade_not_newer",
                currentLevel,
            });
        }

        const costs = new Map();

        for (const entry of accountItems || []) {
            const name = String(entry?.name || "").toLowerCase();
            const quantity = Number(entry?.quantity);

            if (!/^[a-z0-9_]+$/.test(name) ||
                !Number.isSafeInteger(quantity) ||
                quantity <= 0) {

                return res.status(400).json({
                    error: "invalid_account_cost"
                });
            }

            const templateId = `AccountResource.${name}`;

            costs.set(
                templateId,
                (costs.get(templateId) || 0) + quantity
            );
        }

        const stacksByTemplate = new Map();

        for (const [templateId, required] of costs) {
            const stacks = Object.entries(profile.items)
                .filter(([, item]) =>
                    String(item.templateId || "").toLowerCase() ===
                    templateId.toLowerCase()
                );

            const available = stacks.reduce(
                (sum, [, item]) =>
                    sum + Math.max(
                        0,
                        Number(item.quantity) || 0
                    ),
                0
            );

            if (available < required) {
                return res.status(409).json({
                    error: "insufficient_account_items",
                    templateId,
                    required,
                    available,
                });
            }

            stacksByTemplate.set(templateId, stacks);
        }

        const spent = [];

        for (const [templateId, required] of costs) {
            let remaining = required;

            for (const [itemId, item] of stacksByTemplate.get(templateId)) {
                if (!remaining) break;

                const current = Math.max(
                    0,
                    Number(item.quantity) || 0
                );

                const taken = Math.min(
                    current,
                    remaining
                );

                remaining -= taken;

                if (current - taken <= 0) {
                    delete profile.items[itemId];
                }
                else {
                    item.quantity = current - taken;
                }

                profile.markModified(`items.${itemId}`);
            }

            spent.push(
                `${required} ${templateId}`
            );
        }

        stats.limbo_outposts =
            stats.limbo_outposts || {};

        stats.limbo_outposts[outpostNumber] = {
            ...currentLevels,
            [structure]: nextLevel,
        };
        syncStructureQuests(profile);

        profile.markModified("stats");

        profile.rvn += 1;
        profile.commandRevision += 1;

        await profile.save();

        console.log(
            `[OT6.5] ${accountId} upgraded ${structure} to level ${nextLevel} in outpost ${outpostNumber}${spent.length ? `, spent ${spent.join(", ")}` : ""}`
        );

        res.json({
            ok: true,
            level: nextLevel,
        });
    });


    // Mission completion, rewards and quest progression.
    app.post("/fortnite/api/game/v2/ot65/mission/end", async (req, res) => {
        if (!isLocal(req)) {
            return res.status(403).json({ error: "local_only" });
        }

        const {
            accountId,
            theaterId,
            missionGuid,
            victory,
            outpost, defenseLevel
        } = req.body || {};

        if (!kAccountId.test(accountId || "") ||
            typeof theaterId !== "string" ||
            !theaterId ||
            typeof missionGuid !== "string" ||
            !missionGuid ||
            typeof victory !== "boolean") {

            return res.status(400).json({
                error: "invalid_mission_report"
            });
        }

        if (!victory) {
            return res.json({
                granted: [],
                completedQuests: [],
                skipped: [],
            });
        }

        const selected = worldInfo.missions.find(t=>t.theaterId===theaterId)?.availableMissions.find(m=>m.missionGuid===missionGuid);
        const reportedOutpost = Number(outpost) || 0;
        const realOutpost = Number((selected?.missionGenerator || '').match(/MissionGen_TheOutpost_PvE_0([1-4])(?:\.|$)/)?.[1]) || 0;
        if (reportedOutpost && (reportedOutpost !== realOutpost || realOutpost !== regionAccess.regionOf(theaterId))) return res.status(400).json({error:"invalid_outpost_mission"});
        if (defenseLevel!==undefined && (!realOutpost || realOutpost!==reportedOutpost || !Number.isInteger(defenseLevel) || defenseLevel<0 || defenseLevel>6)) return res.status(400).json({error:"invalid_defense_level"});
        const rewards = missionRewards(theaterId,missionGuid);

        if (!rewards) {
            return res.status(404).json({
                error: "mission_not_found"
            });
        }

        const profile = await ProfileModel.findOne({
            accountId,
            profileId: "profile0"
        });

        if (!profile) {
            return res.status(404).json({
                error: "profile_not_found"
            });
        }

        const wrapper = new ProfileWrapper(profile);

        const granted = [];
        const skipped = [];
        const completedQuests = [];

        // Mission rewards.
        for (const reward of rewards) {
            const templateId = profileItemOf(reward.itemType);

            if (!templateId || !getItem(templateId)) {
                skipped.push(reward.itemType);
                continue;
            }

            const quantity = Math.max(
                1,
                Number(reward.quantity) || 1
            );

            wrapper.addQuantity(
                templateId,
                quantity
            );

            granted.push({
                templateId,
                quantity,
            });
        }

        // The original badge definition is recorded only for a confirmed matching mission victory.
        const badge=victoryBadge(selected);
        const badges=[];
        if (badge) {
            wrapper.addQuantity(badge,1);
            badges.push({templateId:badge,quantity:1});
        }
        // Normal mission quest objectives.
        const progress = outpost && defenseLevel !== undefined ? [] : missionProgress(
            theaterId,
            missionGuid,
            profile,
            Number(outpost) || 0
        );

        const objectiveChanged =
            quests.advanceObjectives(
                profile,
                progress,
                false
            );

        // Complete the corresponding active outpost quest.
        const outpostNumber = Number(outpost) || 0;

        if (outpostNumber >= 1 && outpostNumber <= 4 && defenseLevel !== undefined) {
            const prior=completedLevel(profile,outpostNumber);
            if(Number.isInteger(defenseLevel) && defenseLevel===prior+1 && defenseLevel<=6) {
                const id=`Quest.outpostquest_t${outpostNumber}_l${defenseLevel}`;
                if(quests.completeQuest(profile,id)) completedQuests.push(id);
            }
        } else if (outpostNumber >= 1 && outpostNumber <= 4) {
            const outpostQuest = Object.values(profile.items)
                .filter((item) =>
                    new RegExp(
                        `^Quest\\.outpostquest_t${outpostNumber}_l\\d$`,
                        "i"
                    ).test(item.templateId || "") &&
                    questState(item) === "active"
                )
                .sort((a, b) =>
                    String(a.templateId).localeCompare(
                        String(b.templateId)
                    )
                )[0];

            if (outpostQuest &&
                quests.completeQuest(
                    profile,
                    outpostQuest.templateId
                )) {

                completedQuests.push(
                    outpostQuest.templateId
                );
            }
        }

        const shieldChanged = syncCompletedOutposts(profile);
        if (granted.length || badges.length ||
            completedQuests.length ||
            objectiveChanged || shieldChanged) {

            profile.markModified("items");
            profile.markModified("stats");

            await profile.save();
        }

        console.log(
            `[OT6.5] mission ${missionGuid} won by ${accountId}: granted ${JSON.stringify(granted)}, completed ${JSON.stringify(completedQuests)}, skipped ${JSON.stringify(skipped)}`
        );

        res.json({
            granted,
            completedQuests,
            skipped,
            badges,
        });
    });

}, {
    // Atlas helpers, exported so the gameserver hook and the tests can use
    // them directly without going through HTTP.
    isAtlasActor,
    isAtlasShell,
    atlasHealthOf,
    atlasVitals,
    atlasStateOf,
    atlasStatusOf,
    atlasReady,
    atlasDamageReport,
    publishAtlasDamage,
    atlasPlacementOf: isAtlasActor,

    missionProgress,
    profileItemOf,
    missionRewards,
    materialTemplateIdOfPath,
    templateIdOfPath,
    isTemporaryStock,
});
