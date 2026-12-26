-- EatMe: the arm that puts a bottle on a shelf of the fridge, as in the game's own take: the shoulders turn, the arm stretches, the back
-- hardly bends. eatme_screen.asi lays the body out, this says where to and how far on the way. The bottle stays held by the game all the
-- way. (Tried in game: one of the game's arm moves makes it let go of the bottle; its "touch that point" keeps the elbow folded.)

local B = require("eatme_base")
local game, log = B.game, B.log

local Arm = {}

local IN, OUT = 0.6, 0.55 -- s, to go there and to come back
local THERE, LATEST = 0.08, 1 -- the hand has come that near (m), or this long after (s): the bottle is on the shelf
local IN_BAG, OUT_BAG = 0.8, 0.7 -- s, the same to the bag: further, round in front of the chest and back in front of the belly, as long as the game's own move
local STAY = 0.1 -- s, the empty hand
local SHORT, LOW = 0.32, 0.05 -- m: the hand stops that far before the bottle's place, and under it, as in the game's own take
local FORE, SIDE = 0.16, 0.61 -- radians, at most: 9 degrees forward, the shoulders turned by 35 (the game's take: about 20 and a step)
local ARM, GAIN = 0.5, 0.24 -- m: what the arm does alone, and from there to a full turn
type Side = { name: string, arm: number, hand: string, shoulder: string, turn: number }
local SIDES: { Side } = {
    { name = "right", arm = 1, hand = "skel_r_hand", shoulder = "skel_r_upperarm", turn = 1 },
    { name = "left", arm = 2, hand = "skel_l_hand", shoulder = "skel_l_upperarm", turn = -1 },
}

-- The hand goes to a place that moves with you (the bag on your arm), and says when it is there.
export type Into = { at: () -> B.Spot?, done: () -> () }
type Move = { into: Into?, side: Side, bone: number, to: B.Spot, need: number, from: number, far: number, t: number, there: number?, times: number }
local now = { move = nil :: Move? }

local function bone(me: any, name: string): (B.Spot?, number)
    local index = game("bone_named", me, vise.joaat(name))
    if type(index) ~= "number" or index <= 0 then
        return nil, 0
    end
    local x, y, z = game("bone_at", me, index)
    return if type(x) == "number" then { x = x, y = y, z = z } else nil, index
end

local function ease(k: number): number
    k = math.clamp(k, 0, 1)
    return k * k * (3 - 2 * k)
end

-- A place seen from the ped: to its right, in front of it, above it. Then where the ped faces.
local function seen_from(me: any, p: B.Spot): (B.Spot?, B.Spot?)
    local x, y, z = game("offset", me, 0, 0, 0)
    if type(x) ~= "number" then
        return nil
    end
    local v, front = {}, nil :: B.Spot?
    for i = 1, 3 do
        local ax, ay, az = game("offset", me, if i == 1 then 1 else 0, if i == 2 then 1 else 0, if i == 3 then 1 else 0)
        if type(ax) ~= "number" then
            return nil
        end
        v[i] = (ax - x) * (p.x - x) + (ay - y) * (p.y - y) + (az - z) * (p.z - z)
        if i == 2 then
            front = { x = ax - x, y = ay - y, z = 0 }
        end
    end
    return { x = v[1], y = v[2], z = v[3] }, front
end
Arm.seen_from = seen_from

local function lay(me: any, m: Move, k: number): (boolean, number, number)
    local seen, front = seen_from(me, m.to)
    if seen == nil then
        return false, 0, 9
    end
    if front ~= nil and m.there ~= nil then
        front.x, front.y = front.x * 2, front.y * 2 -- twice as long: on the way back, another way than there
    end
    return B.lean(me, { fore = FORE * m.need * k, side = SIDE * m.need * k * m.side.turn, k = k, arm = m.side.arm, world = m.to, seen = seen, front = if m.into ~= nil then front else nil })
end

-- shelf: where the bottle goes. No bottle: the empty right hand, for things out of a box. into: a bag, not a shelf; the hand goes all the
-- way, round in front of the chest, and the shoulders stay: the bag hangs from them. False: the arm can't, nothing was changed.
function Arm.start(me: any, bottle: any, shelf: B.Spot?, into: Into?): boolean
    local at = if bottle ~= nil then B.where(bottle) else nil
    if now.move ~= nil or (bottle ~= nil and at == nil) then
        return false
    elseif shelf == nil then
        log("arm: no place seen on the shelves")
        return false
    end
    local side, hand, index, near = nil :: Side?, nil :: B.Spot?, 0, 0.45
    if at == nil then
        side = SIDES[1]
        hand, index = bone(me, SIDES[1].hand)
    end
    for _, s in if at ~= nil then SIDES else {} do
        local h, i = bone(me, s.hand)
        if h ~= nil and B.apart(at :: B.Spot, h) < near then
            side, hand, index, near = s, h, i, B.apart(at, h)
        end
    end
    if side == nil or hand == nil then
        log(if at ~= nil then "arm: the bottle is in neither hand" else "arm: no hand")
        return false
    end
    local shoulder = bone(me, side.shoulder) or hand
    local flat = math.max(B.flat(shoulder, shelf), 0.01)
    local k = math.min(SHORT / flat, 1)
    local to = { x = shelf.x + (shoulder.x - shelf.x) * k, y = shelf.y + (shoulder.y - shelf.y) * k, z = shelf.z - LOW }
    if into ~= nil then
        to = shelf
    end
    local far, from = B.apart(shoulder, to), B.apart(hand, to)
    local m: Move = { into = into, side = side, bone = index, to = to, need = if into ~= nil then 0 else math.clamp((far - ARM) / GAIN, 0, 1), from = from, far = far, t = 0, there = nil, times = 0 }
    local can, times = lay(me, m, 0)
    log("arm: %s hand to the %s, %.2f m away, %.2f m from the shoulder; %s", side.name, if into ~= nil then "bag" else "shelf", from, far, if can then string.format("the shoulders turn %d%%", m.need * 100) else "the body cannot be moved")
    if not can then
        return false
    end
    local seen = if into ~= nil then seen_from(me, to) else nil
    if seen ~= nil then
        log("arm: the bag is %.2f m to his right, %.2f in front, %.2f up", seen.x, seen.y, seen.z)
    end
    m.times = times
    now.move = m
    return true
end

function Arm.stop()
    now.move = nil
end
function Arm.busy(): boolean
    return now.move ~= nil
end

-- Every frame: the body goes back as the game has it if it is not told again. True once, when the bottle is on the shelf.
function Arm.tick(dt: number, me: any): boolean
    local m = now.move
    if m == nil then
        return false
    end
    m.t += dt
    if me == nil then
        now.move = nil
        return m.there == nil and m.into == nil
    end
    if m.into ~= nil then
        m.to = m.into.at() or m.to
    end
    local back = if m.there ~= nil then m.t - m.there - STAY else 0
    local go, come = if m.into ~= nil then IN_BAG else IN, if m.into ~= nil then OUT_BAG else OUT
    if back >= come then
        now.move = nil
        return false
    end
    local _, times, left = lay(me, m, ease(m.t / go) * (1 - ease(back / come)))
    if m.there ~= nil or m.t < go then
        return false
    end
    local x, y, z = game("bone_at", me, m.bone)
    local near = if type(x) == "number" then B.apart({ x = x, y = y, z = z }, m.to) else 9
    if near >= THERE and m.t < LATEST then
        return false
    end
    m.there = m.t
    local shoulder = bone(me, m.side.shoulder)
    log("arm: there after %.2f s, the hand came from %.2f to %.2f m (%.2f by the plugin), the shoulder from %.2f to %.2f m, body moved %d times", m.t, m.from, near, left, m.far, if shoulder ~= nil then B.apart(shoulder, m.to) else 0, times - m.times)
    if m.into ~= nil then
        m.into.done()
        return false
    end
    return true
end

return Arm
