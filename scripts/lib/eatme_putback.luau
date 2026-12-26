-- EatMe: a bottle in hand goes back in the fridge, by the "Put Back" row of its list (eatme_screen.asi adds it). The bottle leaves the
-- hand only once the game has counted it at home and the arm is at the shelf (eatme_arm). The way to take it out of the hand is the
-- game's (its "Put Back" elsewhere): let go, end of the carrying. Only then does the game's script hear that you are done, and shuts the door.

local B = require("eatme_base")
local MODELS = require("eatme_shelf_models")
local Arm = require("eatme_arm")
local Goods = require("eatme_goods")
local game, log = B.game, B.log

local Back = {}

local SIP = 0xB28E0759 -- the gesture's state while one drinks; only held, it is 65D42F41 (seen in game)
local FITS: { [number]: boolean } = { [0xF1141769] = true } -- what a fridge takes; Sprunk Fuel is not on the hotel's shelves
for _, item in MODELS do
    FITS[item] = true
end
for _, item in Goods.snack_homes do
    FITS[item] = true
end
for item in Goods.cold do
    FITS[item] = true
end
for item in Goods.cold_of do
    FITS[item] = true
end
for item in Goods.packs do
    FITS[item] = true
end

-- left: how many bottles are left in a pack you have opened, nil for anything else. The game itself forgets it: back in the fridge or taken
-- again, its pack is full.
type Held = { entity: any, item: number, sip: boolean, told: string, left: number? }
type Pack = { entity: any, item: number, single: number, out: number, last: any, t: number }
local PACK = 6
local pack = nil :: Pack?
type Gone = { entity: any, t: number, step: number }
local now = { t = 0, held = nil :: Held?, gone = nil :: Gone?, going = nil :: { entity: any, item: number, n: number }?, leave = nil :: { t: number, free: number, latest: number }? }
local AFTER, LATEST = 0.25, 6 -- s: from the bottle on its shelf to the door; the door in any case

-- Out of the hand and out of the room. Hidden first: whatever the game does next, no bottle falls on the floor.
local function take(entity: any)
    if not vise.native.handle_valid(entity) or game("exists", entity) ~= true then
        return
    end
    local me = B.player()
    game("keep_entity", entity, true, true)
    game("set_visible", entity, false)
    if me ~= nil and game("held_by", entity, me) == true then
        game("put_down", entity, false, false)
        game("carry_end", entity)
    end
    game("delete_object", buffer.fromstring(entity))
    now.held, now.gone = nil, { entity = entity, t = 0, step = 0 }
end

-- Our row was picked: the game's script waits in front of the open fridge until it is told to leave.
function Back.picked(latest: number?)
    now.leave = { t = 0, free = 0, latest = latest or LATEST }
end
function Back.leaving(): boolean
    return now.leave ~= nil
end
local function leave(): boolean
    local said = B.leave_fridge()
    if said == 3 then
        local me = B.player()
        log("fridge: the game's script does not listen, the player is asked to leave the fridge")
        if me ~= nil then
            game("leave_state", me, 0, 1)
        end
    end
    return said ~= 1
end
-- Back on that place of the shelf, n on it at once (an opened pack). True: gone at once; false: the arm is on its way, see Back.tick.
function Back.put(entity: any, item: number, shelf: B.Spot?, n: number?): boolean
    local me = B.player()
    if me ~= nil and vise.native.handle_valid(entity) and game("exists", entity) == true and game("held_by", entity, me) == true and Arm.start(me, entity, shelf) then
        now.held, now.going = nil, { entity = entity, item = item, n = n or 1 }
        return false
    end
    take(entity)
    return true
end
-- Counted at home, but still in the hand.
function Back.going(): (number?, number)
    if now.going == nil then
        return nil, 0
    end
    return now.going.item, now.going.n
end
-- The script stops, or another game is loaded.
function Back.close()
    Arm.stop()
    if now.going ~= nil then
        take(now.going.entity)
        now.going = nil
    end
    if now.leave ~= nil then
        now.leave = nil
        leave()
    end
end

local function watch_gone(dt: number)
    local gone = now.gone
    if gone == nil then
        return
    end
    gone.t += dt
    if gone.t < 0.3 then
        return
    end
    gone.t = 0
    gone.step += 1
    if game("exists", gone.entity) ~= true then
        log("fridge: put back, out of the hand")
        now.gone = nil
    elseif gone.step > 3 then
        log("fridge: put back, but the game keeps the bottle (hidden)")
        now.gone = nil
    else
        game("delete_object", buffer.fromstring(gone.entity))
    end
end

local function on_you(entity: any, me: any): boolean
    return vise.native.handle_valid(entity) and game("exists", entity) == true and game("held_by", entity, me) == true
end
-- Each bottle that comes out of a pack is a new object: they are counted as long as the pack is on you.
local function follow_pack(me: any, thing: any, item: number)
    local p = pack
    local single = Goods.packs[item]
    if single ~= nil then
        if p == nil or p.entity ~= thing then
            -- the same pack made again by the game, a moment after a bottle came out of it, keeps its count
            local same = p ~= nil and p.item == item and p.out > 0 and p.t < 1 and game("exists", p.entity) ~= true and not Back.at_fridge()
            local out = if same then (p :: Pack).out else 0
            p = { entity = thing, item = item, single = single, out = out, last = nil, t = 0 }
            pack = p
            log("pack: %08X in your hand, %d left%s", item, PACK - out, if same then " (made again by the game)" else "")
        end
        (p :: Pack).t = 0
    elseif p ~= nil and item == p.single and thing ~= p.last and (on_you(p.entity, me) or p.t < 3) and not Back.at_fridge() then
        p.last = thing
        p.out = math.min(p.out + 1, PACK)
        log("pack: one out of %08X, %d left", p.item, PACK - p.out)
    end
end
Back.at_fridge = function(): boolean return false end -- its list is open: a bottle in hand comes from there

local function look(me: any): Held?
    local thing = game("first_carried", me)
    if thing == nil or not vise.native.handle_valid(thing) or game("exists", thing) ~= true then
        return nil
    end
    local held = now.held
    if held == nil or held.entity ~= thing then
        held = { entity = thing, item = game("item_of", thing) or 0, sip = false, told = "", left = nil }
    end
    local h = held :: Held
    follow_pack(me, thing, h.item)
    h.left = if pack ~= nil and pack.entity == thing and pack.out > 0 then PACK - pack.out else nil
    -- Left with a bottle in hand, he takes a sip by himself (seen in game): it can still go back, only not while he drinks
    local state = if game("running", me, false) == true then game("state", me) or 0 else 0
    h.sip = state == SIP
    local told = string.format("item %08X, state %08X%s", h.item, state, if h.sip then ", drinking" else "")
    if FITS[h.item] and told ~= h.told then
        h.told = told
        log("hand: %s", told)
    end
    return h
end

-- What is in hand and can go back in a fridge.
function Back.ready(): Held?
    local held = now.held
    return if held ~= nil and FITS[held.item] and not held.sip and held.left ~= 0 and game("mission") ~= true then held else nil
end

-- busy: the game has not counted it yet. True when the bottle has just come to the shelf.
function Back.tick(dt: number, busy: boolean): boolean
    watch_gone(dt)
    local me = B.player()
    local going, there = now.going, Arm.tick(dt, me)
    if going ~= nil and there then
        now.going = nil
        take(going.entity)
    end
    local out = now.leave
    if out ~= nil then
        out.t += dt
        out.free = if busy or now.going ~= nil then 0 else out.free + dt
        if (out.free >= AFTER or out.t >= out.latest) and leave() then
            now.leave = nil
        end
    end
    now.t -= dt
    if now.t > 0 then
        return there
    end
    now.t = 0.15
    if pack ~= nil then
        pack.t = if on_you(pack.entity, me) then 0 else pack.t + 0.15
        if pack.t > 5 then
            pack = nil
        end
    end
    now.held = if me ~= nil and now.gone == nil and now.going == nil then look(me) else nil
    return there
end

return Back
