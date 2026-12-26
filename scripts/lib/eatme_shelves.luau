-- EatMe: what stands on the shelves of the hotel's fridge. The room comes with full shelves; each bottle is an object of its own.
-- Those you don't have at home are hidden, and as many as you have are left: two beers at home, two beers on the shelf.
-- Only hidden, on your side: nothing is deleted, and the room is as before without this script.

local B = require("eatme_base")
local MODELS = require("eatme_shelf_models")
local game, log = B.game, B.log

local Shelves = {}

-- The hotel's fridge. The game never finds it by its model (GET_CLOSEST_OBJECT_OF_TYPE, seen in game): it is looked for among the objects.
local FRIDGE32 = 0xA0F5E9C6
local NEAR, GONE = 6, 25 -- found from this near; left alone from this far
-- Hidden only while you stand at it, and shown again before you walk away: the game turns the far ones into mere pictures, and one that
-- was hidden then never comes back (seen in game: 45 bottles, then 1). While a place loads it does so many times: hence the wait.
-- It also makes the bottles anew while you stand there, some already hidden (425 in one game): so each one is told what it must be.
local AT, AWAY, WAIT = 2.4, 3.2, 3
local OBJECTS = 3
-- Seen from the fridge, which stands on the floor against the wall: where its shelves are, in meters.
local SIDE, BACK, FRONT, LOW, HIGH = 0.38, 0.1, 0.9, 0.9, 2.0

type Bottle = { entity: any, item: number, model: number, depth: number, side: number, up: number }
local now = { t = 0, busy = 0, hand = 0, said = "", fridge = nil :: any, age = 0, walk = 0, at = false }
local shown: { [any]: boolean } = {} -- what each bottle was told: seen or not

local function here(entity: any): boolean
    return vise.native.handle_valid(entity) and game("exists", entity) == true
end
-- Told when it is a new one, or when the game says it is not so.
local function put(entity: any, on: boolean)
    if shown[entity] ~= on or game("is_visible", entity) ~= on then
        game("set_visible", entity, on)
        shown[entity] = on
    end
end

-- Calls what with each object near a place.
local function around(x: number, y: number, z: number, far: number, what: (any) -> ())
    local set = game("set_new", true)
    if type(set) ~= "number" or set == 0 then
        return
    end
    local n = game("set_near", x, y, z, far, set, OBJECTS)
    for i = 0, math.min(if type(n) == "number" then n else 0, 400) - 1 do
        local thing = game("set_item", i, set)
        local entity = if type(thing) == "number" then game("set_entity", thing) else nil
        if entity ~= nil and vise.native.handle_valid(entity) then
            what(entity)
        end
    end
    game("set_free", set)
end

-- Kept once found: it is let go only when the room is gone, or you are far from it.
local function find_fridge(at: B.Spot): any
    local fridge = now.fridge
    if fridge ~= nil then
        local spot = if here(fridge) then B.where(fridge) else nil
        if spot ~= nil and B.flat(at, spot) < GONE then
            return fridge
        end
        now.fridge, now.at = nil, false
        log("shelves: away from the fridge")
    end
    around(at.x, at.y, at.z, NEAR, function(entity)
        if now.fridge == nil and game("model_of", entity) == FRIDGE32 then
            now.fridge, now.age = entity, 0
        end
    end)
    return now.fridge
end

-- The bottles on its shelves, but not the one in your hand.
local function bottles(fridge: any, me: any): { Bottle }
    local ox, oy, oz = game("offset", fridge, 0, 0, 0)
    local xx, xy = game("offset", fridge, 1, 0, 0)
    local yx, yy = game("offset", fridge, 0, 1, 0)
    local list: { Bottle } = {}
    if type(ox) ~= "number" or type(xx) ~= "number" or type(yx) ~= "number" then
        return list
    end
    around(ox, oy, oz + 1.4, 1.5, function(entity)
        local at = B.where(entity)
        if at ~= nil then
            local dx, dy, up = at.x - ox, at.y - oy, at.z - oz
            local side = math.abs(dx * (xx - ox) + dy * (xy - oy))
            local depth = math.abs(dx * (yx - ox) + dy * (yy - oy))
            if side < SIDE and depth > BACK and depth < FRONT and up > LOW and up < HIGH and (me == nil or game("held_by", entity, me) ~= true) then
                local model = game("model_of", entity)
                table.insert(list, { entity = entity, item = MODELS[model] or 0, model = model, depth = depth, side = side, up = up })
            end
        end
    end)
    return list
end

local function front(a: Bottle, b: Bottle): boolean
    return a.depth > b.depth
end

-- Where the nth bottle of a product stands (the last one when there are fewer); for a product that has no place, the one in front.
function Shelves.place(item: number, nth: number): (B.Spot?, any)
    local fridge = now.fridge
    if fridge == nil or not here(fridge) or not now.at then
        return nil, nil
    end
    local list = bottles(fridge, B.player())
    table.sort(list, front)
    local found, n = nil :: Bottle?, 0
    for _, b in list do
        if b.item == item and n < nth then
            found, n = b, n + 1
        end
    end
    found = found or list[1]
    return if found ~= nil then B.where(found.entity) else nil, fridge
end

-- The room as the game has it: those standing there now, and any other we had hidden.
function Shelves.show_all()
    if next(shown) == nil then
        return
    end
    local fridge, lost = now.fridge, 0
    if fridge ~= nil and here(fridge) then
        for _, b in bottles(fridge, B.player()) do
            put(b.entity, true)
        end
    end
    for entity, on in shown do
        if not on and here(entity) then
            game("set_visible", entity, true)
        elseif not on then
            lost += 1
        end
    end
    log("shelves: as the room has them%s", if lost > 0 then string.format(", %d hidden ones are gone", lost) else "")
    shown = {}
    now.said = ""
end

local function distance(me: any, fridge: any): number?
    local a = if me ~= nil then B.where(me) else nil
    local b = if here(fridge) then B.where(fridge) else nil
    return if a ~= nil and b ~= nil and math.abs(a.z - b.z) < 2 then B.flat(a, b) else nil
end

-- total: how many of each product at home, or nil when the game can't say: the shelves are then left as the room has them.
function Shelves.tick(dt: number, total: { [number]: number }?, opened: boolean)
    if opened then
        now.busy, now.t, now.walk = 20, 0, 0
    end
    now.age += dt
    now.walk -= dt
    now.t -= dt
    now.busy -= dt
    now.hand -= dt
    local me = B.player()
    if me ~= nil and now.busy > 0 and now.hand <= 0 then -- a bottle taken in hand must be seen
        now.hand = 0.1
        for entity, on in shown do
            if not on and here(entity) and game("held_by", entity, me) == true then
                put(entity, true)
            end
        end
    end
    -- how far you are is looked at often: you can run
    local fridge = now.fridge
    if now.walk <= 0 and fridge ~= nil then
        now.walk = 0.15
        local far = distance(me, fridge)
        local at = far ~= nil and far < (if now.at then AWAY else AT) and (now.at or now.age > WAIT or opened)
        if at ~= now.at then
            now.at, now.t = at, 0
        end
    end
    if now.t > 0 then
        return
    end
    now.t = if now.busy > 0 then 0.3 else 1
    local spot = if me ~= nil then B.where(me) else nil
    fridge = if spot ~= nil then find_fridge(spot) else nil
    if total == nil or fridge == nil or not now.at then -- not known, or not at it: the room is seen as the game has it
        Shelves.show_all()
        return
    end
    local list = bottles(fridge, me)
    table.sort(list, front) -- those near the door stay
    local left = table.clone(total)
    local seen, stay = {} :: { [number]: number }, 0
    local still: { [any]: boolean } = {}
    for _, b in list do
        local n = left[b.item] or 0
        seen[b.model] = (seen[b.model] or 0) + 1
        if n > 0 then
            left[b.item] = n - 1
            stay += 1
        end
        put(b.entity, n > 0)
        still[b.entity] = n > 0
    end
    shown = still -- those made anew are forgotten
    local words = {}
    for model, n in seen do
        table.insert(words, string.format("%08X x%d%s", model, n, if MODELS[model] ~= nil then "" else " (?)"))
    end
    table.sort(words)
    local said = string.format("%d on the shelves, %d shown: %s", #list, stay, table.concat(words, ", "))
    if said ~= now.said then
        now.said = said
        log("shelves: %s", said)
        local where, wrong = {}, 0
        for _, b in list do
            if still[b.entity] then
                table.insert(where, string.format("%08X %.2f/%.2f/%.2f", b.model, b.side, b.depth, b.up))
            end
            if game("is_visible", b.entity) ~= still[b.entity] then
                wrong += 1
            end
        end
        log("shelves: seen: %s; %d not as told", table.concat(where, ", ", 1, math.min(#where, 8)), wrong)
    end
end

return Shelves
