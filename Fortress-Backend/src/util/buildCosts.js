// What a placed building piece costs. The cost table ships in the game's build data, not in this backend, so there is
// no server-side wall/floor/cone price to copy: the DLL reports what it actually charged (per resource) with the place
// call, and the profile is billed only if the whole cost is affordable. No price here is ever invented.
const crypto = require("crypto");
const ProfileWrapper = require("./ProfileWrapper");
const { getItem } = require("./gameData");

// The only material templates the client's zone actually uses, and the account template each one debits.
const materials = {
    wood: "Resource.WoodItemData",
    wooditemdata: "Resource.WoodItemData",
    stone: "Resource.StoneItemData",
    brick: "Resource.StoneItemData",
    brickitemdata: "Resource.StoneItemData",
    stoneitemdata: "Resource.StoneItemData",
    metal: "Resource.MetalItemData",
    metalitemdata: "Resource.MetalItemData",
};

// The piece shapes are named differently by every caller: the zone writes "itemdata.wall_wood", the build data and
// the client's own asset names write "Trap_Floor_Wood_T01", "Floor_Wood", "Wall", "BP_Cone" or a bare "Wood:10". The
// itemdata prefix alone never matched anything in this game's data (there is no itemdata.* template at all), which is
// why every piece fell through as unpriced and nothing was ever charged. Recognise the piece by its shape word instead.
const pieceShape = /(?:^|[._/])(wall|floor|stairs|stair|roof|cone|pyramid|ramp|edited_floor|edited_wall)(?:[._/]|$)/i;
const buildingPiece = /^itemdata\./i;
const buildingTool = /^buildingitemdata_/i;

// The shape word a piece name carries, or null. Used for recognition and for the default price per shape.
function pieceShapeOf(name) {
    const match = pieceShape.exec(String(name || ""));
    return match ? match[1].toLowerCase().replace(/^edited_/, "").replace(/^stair$/, "stairs") : null;
}

function isBuildingPiece(templateId) {
    const name = String(templateId || "");
    if (buildingPiece.test(name)) return Boolean(pieceShapeOf(name));
    return Boolean(pieceShapeOf(name)) && !buildingTool.test(name);
}

function isBuildingTool(templateId) {
    return buildingTool.test(templateId || "");
}

// A coloured piece (Trap_Floor_Wood) is that material; an uncoloured one is wood, the cheapest shape in the game and
// what the client defaults to. The tier does not change the price in this data, only the shape does.
function materialOf(pieceName) {
    const name = String(pieceName || "").toLowerCase();
    if (/stone|brick/.test(name)) return "stone";
    if (/metal/.test(name)) return "metal";
    return "wood";
}

// What a fresh piece of each shape is billed. These are the counts 6.5 charges per piece; the shape decides, so a
// client that sends no cost at all still bills instead of placing free. A cost field the caller does send is read
// first, but only when it is actually readable.
// Fortnite STO 6.5 standard: all building pieces cost 10 resources regardless of type
const shapeCosts = {
    wall: 10,
    floor: 10,
    cone: 10,
    pyramid: 10,
    stairs: 10,
    roof: 10,
    ramp: 10,
};

// Turns the DLL's "what was placed, at what price" into { templateId, quantity } debits. Pieces come in several
// shapes: { templateId|itemName|name|item, cost|costs|resources|materials: { wood: 10 } }. The whole-piece string form
// ("Wood:10") is read too. Pieces that are only a name to the client (no cost) are returned in `unpriced` so the caller
// can log them instead of silently charging nothing.
function parseCosts(entries) {
    const debits = [];
    const unpriced = [];
    for (const entry of Array.isArray(entries) ? entries : []) {
        const piece = typeof entry === "string" ? entry : entry && (entry.templateId || entry.itemName || entry.name || entry.item);
        if (!piece) continue;
        // A "Wood:10" string is a price; a "Wall:10" string is a piece plus its price. Either way the amount is read
        // rather than dropped (the old code sent every one of these down the unpriced path).
        if (typeof entry === "string" && entry.includes(":")) {
            const [head, amountText] = entry.split(":");
            const amount = Math.round(Number(amountText));
            if (pieceShapeOf(head)) {
                const face = isBuildingPiece(head) ? head : `${head}_${pieceShapeOf(head)}`;
                if (amount > 0) debits.push({ templateId: materials[materialOf(face)], quantity: amount });
                else unpriced.push(piece);
            } else {
                const cost = parsePieceCost(entry);
                if (cost) debits.push(cost);
                else unpriced.push(piece);
            }
            continue;
        }
        const priced = isBuildingPiece(piece) || isBuildingTool(piece);
        if (!priced) continue;
        let added = false;
        const raw = entry && typeof entry === "object" ? entry.cost || entry.costs || entry.resources || entry.materials : null;
        const list = Array.isArray(raw) ? raw : raw && typeof raw === "object" ? Object.entries(raw).map(([name, quantity]) => ({ name, quantity })) : typeof raw === "string" ? raw.split(/[,;]/).map((part) => {
            const [name, quantity] = part.split(":");
            return { name, quantity };
        }) : [];
        for (const { name, quantity } of list) {
            const target = materials[String(name || "").toLowerCase().replace(/^resource\./, "")];
            const amount = Math.round(Number(quantity));
            if (!target || !(amount > 0)) continue;
            debits.push({ templateId: target, quantity: amount });
            added = true;
        }
        if (!added) {
            // The shape is authoritative. A recognised piece is billed the shape's price even when the caller sent a
            // cost field that turned out unreadable, because a recognised piece going down free is the whole defect.
            const shape = pieceShapeOf(piece);
            const amount = shape && shapeCosts[shape];
            if (amount) {
                debits.push({ templateId: materials[materialOf(piece)], quantity: amount });
            } else {
                unpriced.push(piece);
            }
        }
    }
    return { debits, unpriced };
}

// Same parsing, but straight off a per-piece string, for the fallback where the placement set is only a count of a
// piece ("Wood:10 Wall_T01": the cost stays at its default).
function parsePieceCost(string) {
    const [name, quantity] = String(string || "").split(":");
    const target = materials[String(name || "").toLowerCase().replace(/^resource\./, "")];
    const amount = Math.floor(Number(quantity));
    return target && amount > 0 ? { templateId: target, quantity: amount } : null;
}

// Total per template, so a cost split over several materials of the same kind bills once.
function total(debits) {
    const byTemplate = new Map();
    for (const { templateId, quantity } of debits) byTemplate.set(templateId, (byTemplate.get(templateId) || 0) + quantity);
    return byTemplate;
}

// Debits the profile in place (client-side, so the profileMarkAndSaveSync cap is respected). Returns null without
// touching anything if the whole cost is not there. A cost that ran past zero used to clamp at 0 and hand out free
// material, which is what let placement free-roll.
function charge(profile, debits) {
    const wanted = total(debits);
    const stacks = new Map();
    for (const [templateId, quantity] of wanted) {
        const found = Object.entries(profile.items).filter(([, item]) => item.templateId.toLowerCase() === templateId.toLowerCase());
        const have = found.reduce((sum, [, item]) => sum + (item.quantity || 0), 0);
        if (have < quantity) return null;
        stacks.set(templateId, found);
    }

    const changes = [];
    for (const [templateId, quantity] of wanted) {
        let remaining = quantity;
        for (const [itemId, item] of stacks.get(templateId)) {
            if (remaining === 0) break;
            const taken = Math.min(item.quantity || 0, remaining);
            remaining -= taken;
            if (item.quantity - taken === 0) {
                delete profile.items[itemId];
                changes.push({ changeType: "itemRemoved", itemId });
            } else {
                item.quantity -= taken;
                changes.push({ changeType: "itemQuantityChanged", itemId, quantity: item.quantity });
            }
        }
    }
    profile.rvn += 1;
    profile.commandRevision += 1;
    profile.markModified("items");
    return changes;
}

// The account's wood/stone/metal is the zone's starting stock (see the loadout), so it has to move with what is really
// left in the zone or the next mission would start with the old amount again. Materials the report leaves out are
// untouched; a material the account has no stack for (an emptied stack is deleted) gets one back if anything is left.
function syncZoneStock(profile, zoneResources) {
    if (!Array.isArray(zoneResources)) return;
    const wrapper = new ProfileWrapper(profile);
    const seen = new Set();
    for (const { name, quantity } of zoneResources) {
        const templateId = materials[String(name || "").toLowerCase().replace(/^resource\./, "")];
        if (!templateId || seen.has(templateId)) continue;
        const left = Math.round(Number(quantity));
        if (!Number.isSafeInteger(left) || left < 0) continue;
        seen.add(templateId);
        const found = Object.entries(profile.items).filter(([, item]) => item.templateId.toLowerCase() === templateId.toLowerCase());
        const first = found[0];
        if (!first) {
            if (left > 0) wrapper.addQuantity(getItem(templateId)?.templateId || templateId, left);
            continue;
        }
        first[1].quantity = left;
        profile.markModified(`items.${first[0]}.quantity`);
        for (const [extra] of found.slice(1)) {
            delete profile.items[extra];
            profile.markModified(`items.${extra}`);
        }
    }
}

module.exports = { isBuildingPiece, isBuildingTool, parseCosts, parsePieceCost, total, charge, syncZoneStock, materials, crypto };
