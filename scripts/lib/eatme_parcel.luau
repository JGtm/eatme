-- EatMe: what a courier leaves you: the bag of a restaurant, the box of a grocery. Yours like any other thing you carry: the game's own
-- buttons put it down, pick it up and stow it. Here: where it is now, and when it goes (empty, left behind, a mission).

local B = require("eatme_base")
local game, log = B.game, B.log

local Parcel = {}
Parcel.__index = Parcel

local LEFT_HAND, RIGHT_HAND = 0xC9843C43, 0xE4B1CF68 -- human_left_hand, human_right_hand
Parcel.HIS_FLAGS = 0x200020000 -- as for passers-by: nobody can take it from him, and he can't put it down
-- What the game's scripts say of a bag you are free to do as you like with (keysgroceries 0x3822-0x3848): 8 and bit 0x20 ON.
-- Missions turn them off, and gamemodes offers neither dropping (8) nor stowing (0x20) without them.
Parcel.YOUR_FLAGS = 0x100000008

export type Kind = { name: string, model: string, carry: number, hand: number, object: number?, side: number, ahead: number, two: boolean }
Parcel.KINDS = {
    -- The full bag, the one the game takes for its own shop bags (gamemodes.story000 0x1A3B49) and gives back from a boot.
    -- "grocery_01a" is the same bag, open and empty. carry: item_med_grocery_bag. object: "Grocery Bag", once it is an object.
    bag = { name = "bag", model = "prop_am_con_bag_player_store_01b", carry = 0x1747DD87, hand = LEFT_HAND, object = 0xB9118460, side = -0.3, ahead = 0.45, two = false },
    -- The delivery company's box, made to be carried: the way to carry it is the one the game keeps for this model (data/ai/carrydata),
    -- and hand 0 lets the game choose, as in its own script "saharadelivery" (0x44377). Two hands: nobody hands it over, he puts it down.
    -- The game stows only articles, and has none for this box: the plugin answers "Sahara Package #2", which is this model in its catalogue.
    box = { name = "box", model = "prop_am_box_cardboard_sahara_02a_carry", carry = 0xDB25C84A, hand = 0, object = nil, side = 0, ahead = 0.7, two = true },
} :: { [string]: Kind }

local FAR = 150 -- m: left on the ground further than that, it goes

local function alive(e: any): boolean
    return e ~= nil and vise.native.handle_valid(e) and game("exists", e) == true
end

function Parcel.new(kind: Kind): any
    return setmetatable({
        kind = kind, gift = nil, away = false, -- away: in the trunk of a car, with what is in it
        shells = 0, -- how many the game keeps in trunks
        left = nil :: (() -> number)?, -- how many things are still in it
        model = nil :: number?,
        car = nil :: any, -- the car a box went into
    }, Parcel)
end

function Parcel:say(fmt: string, ...)
    log(self.kind.name .. ": " .. fmt, ...)
end

function Parcel:empty(): boolean
    return self.left ~= nil and self.left() == 0
end

function Parcel:held(): boolean
    local gift = self.gift
    return gift ~= nil and alive(gift.it) and alive(gift.who) and game("held_by", gift.it, gift.who) == true
end

-- Stowed somewhere (a boot, a seat), it is the game's: never removed here.
function Parcel:stowed(): boolean
    local gift = self.gift
    return gift ~= nil and alive(gift.it) and not self:held() and game("attached", gift.it) == true
end

-- From now on this one is yours, and the game's to look after like the one it gives back from a boot.
function Parcel:own(it: any, who: any, place: string)
    self:let_go("a new one comes")
    game("free_object", buffer.fromstring(it))
    self.gift = { it = it, who = who, age = 0, since = 0, place = place }
end

function Parcel:let_go(why: string)
    local gift = self.gift
    self.gift = nil
    if gift ~= nil and alive(gift.it) then
        self:say("left to the game (%s)", why)
        game("free_object", buffer.fromstring(gift.it))
    end
end

local function remove(it: any, who: any): boolean
    game("keep_entity", it, true, true) -- the game has it: ours first, or it can't be removed
    if alive(who) and game("held_by", it, who) == true then
        game("put_down", it, false, false)
    end
    game("delete_object", buffer.fromstring(it))
    return not alive(it)
end

function Parcel:put_away(why: string)
    if self:stowed() then
        self:let_go(why)
        return
    end
    local gift = self.gift
    self.gift = nil
    if gift ~= nil and alive(gift.it) then
        self:say("put away (%s)", why)
        if not remove(gift.it, gift.who) then
            self:say("still there after that")
        end
    end
end

-- Forgets it, wherever it was, and removes every one like it around you: a save that is loaded can leave some behind. One that is in a
-- trunk is out of reach: it goes when you take it out, since nothing is in it any more. How many went.
local SWEEP, MOST = 60, 10 -- m
function Parcel:clear(): number
    local gift, me, n = self.gift, B.player(), 0
    self.gift, self.away, self.car = nil, false, nil
    if gift ~= nil and alive(gift.it) and remove(gift.it, gift.who) then
        n += 1
    end
    local at = if me ~= nil then B.where(me) else nil
    if at == nil then
        return n
    end
    local model = vise.mm3_64(self.kind.model)
    for _, mission in { true, false } do
        for _ = 1, MOST do
            local h = game("near_object", at.x, at.y, at.z, SWEEP, model, 0, mission)
            if not alive(h) or (game("attached", h) == true and game("held_by", h, me) ~= true) then
                break -- none left, or somebody else's
            elseif not remove(h, me) then
                break
            end
            n += 1
        end
    end
    return n
end

-- Where it is: "arms", "ground", "trunk", or nil when there is none at all (what was in it is then simply on you).
function Parcel:place(): string?
    local gift = self.gift
    if gift ~= nil and alive(gift.it) then
        local me = B.player()
        if me ~= nil and game("held_by", gift.it, me) == true then
            return "arms"
        end
        return if self:stowed() then "trunk" else "ground"
    end
    return if self.away then "trunk" else nil
end

-- How far from you it stands, when it is on the ground.
function Parcel:far(): number?
    local gift, me = self.gift, B.player()
    local at = if me ~= nil then B.where(me) else nil
    local it = if gift ~= nil and alive(gift.it) then B.where(gift.it) else nil
    return if at ~= nil and it ~= nil then B.apart(at, it) else nil
end

-- A new order is paid: all of it is together again, so the old one lying about has nothing left in it.
function Parcel:together()
    self.away = false
    if self.gift ~= nil and not self:held() then
        self:put_away("its food goes with the new order")
    end
end

-- One of ours, seen in your arms after the game made it anew: the bag is an object the game knows, the box is known by its model.
function Parcel:is_mine(thing: any): boolean
    if self.kind.object ~= nil then
        return game("item_of", thing) == self.kind.object
    end
    self.model = self.model or tonumber(string.sub(tostring(vise.mm3_64(self.kind.model)), -8), 16)
    return game("model_of", thing) == self.model
end

-- Stowed, the game removes the object, and makes another one when you take it out: that one is yours again.
-- handing: the one a courier is giving you right now, not one out of a trunk.
function Parcel:back(me: any, handing: any)
    if self.shells < 1 or me == nil or self:held() then
        return
    end
    local thing = game("first_carried", me)
    if thing == nil or not alive(thing) or thing == handing or not self:is_mine(thing) then
        return
    end
    if self.gift ~= nil then
        self:put_away("the other one is back")
    end
    self.shells -= 1
    self.away = false
    self.gift = { it = thing, who = me, age = 0, since = 0, place = "in your arms" }
    self:say("out of the trunk, yours again")
end

-- Lets go of it, should the game's own button not do it: it lands at your feet.
function Parcel:down(): boolean
    if not self:held() then
        return false
    end
    game("put_down", self.gift.it, false, false)
    self:say("put down by you, with the key")
    return true
end

-- What the game knows of a carried thing, on one line of the log: to compare ours with one the game gives itself.
function Parcel.describe(what: string, thing: any)
    local flags = {}
    for bit = 0, 52 do
        if game("carry_flag_is", thing, 2 ^ bit) == true then
            table.insert(flags, tostring(bit))
        end
    end
    local item = game("item_of", thing)
    local me = B.player()
    local hand = "no hand"
    if me ~= nil then
        hand = if game("at_slot", me, LEFT_HAND) == thing then "left hand" elseif game("at_slot", me, RIGHT_HAND) == thing then "right hand" else hand
    end
    -- "item" is guessed by the game from the way it is carried; "written" is what is really on the object: 0 for a piece of scenery.
    log("%s: %s, model %08X, item %08X (written: %08X), type %s, state %s, flags %s", what, hand, game("model_of", thing) or 0, item or 0,
        game("item_written", buffer.fromstring(thing)) or 0, tostring(game("carry_type", thing)), tostring(game("carry_state", thing)),
        table.concat(flags, " "))
end

-- Only looks, every frame: each change of state in your arms is written down. Putting it down is the game's own business.
function Parcel:watch(dt: number)
    local gift = self.gift
    if gift == nil then
        return
    end
    gift.since += dt
    local state = if self:held() then game("carry_state", gift.it) else nil
    if state ~= gift.state then
        self:say("state %s -> %s at %.1f s", tostring(gift.state), tostring(state), gift.since)
        gift.state = state
    end
end

-- Gone from your arms: stowed by the game. It also goes when a save or a place is loaded (the elevator): with no car near, what is in it
-- stays on you.
function Parcel:gone(gift: any, me: any)
    self.gift = nil
    local stowed = gift.place == "in your arms" and me ~= nil and game("is_dead", me) == false and game("mission") ~= true
    if stowed then
        self.shells += 1
        local at = B.where(me)
        local car = if at ~= nil then game("near_vehicle", at.x, at.y, at.z, 7, 0, 127) else nil
        stowed = alive(car)
        self.car = if stowed then { car = car, at = at, t = 0 } else nil
        self.away = stowed and not self:empty()
    end
    self:say("gone (last seen %s)%s", gift.place, if stowed then ", so in the trunk" else "")
end

-- It is only in that trunk while the car is there, and if you were not somewhere else the next moment (the elevator, near a parked car).
function Parcel:look_at_trunk(me: any)
    local trunk = self.car
    if trunk == nil or not self.away then
        self.car = nil
        return
    end
    trunk.t += 0.25
    local at = if trunk.t <= 4 then B.where(me) else nil
    local jumped = at ~= nil and (B.apart(at, trunk.at) > 40 or math.abs(at.z - trunk.at.z) > 8)
    if jumped or not alive(trunk.car) then
        self.car, self.away = nil, false
        self:say("not in a trunk (%s): what was in it is on you", if jumped then "you are somewhere else" else "the car is gone")
    end
end

-- Four times a second.
function Parcel:tick(me: any, handing: any)
    local gift = self.gift
    if gift ~= nil and not alive(gift.it) then
        self:gone(gift, me)
    end
    self:back(me, handing)
    self:look_at_trunk(me)
    gift = self.gift
    if gift == nil then
        return
    end
    if self:empty() and not self:stowed() then
        self:put_away("empty")
    elseif game("mission") == true then
        self:put_away("a mission starts")
    elseif me ~= nil and game("held_by", gift.it, me) == true then
        gift.who = me -- also when the other one picks it up
        if gift.place ~= "in your arms" then
            self:say("back in your arms")
        end
        gift.place = "in your arms"
        gift.age += 0.25
        if not gift.checked and gift.age >= 1 then
            gift.checked = true
            self:say("%s for the game (carrying %s)", if game("first_carried", me) == gift.it then "yours" else "NOT yours", tostring(game("carrying", me)))
            Parcel.describe(self.kind.name, gift.it)
        end
        local driving = game("in_vehicle", me, true, false, false) == true
        if driving and not gift.driving then
            self:say("you get in a vehicle with it")
        end
        gift.driving = driving
    elseif not self:held() then
        local place = if game("attached", gift.it) == true then "stowed" else "on the ground"
        if gift.place ~= place then
            self:say("no longer in your arms, %s", place)
            Parcel.describe(self.kind.name, gift.it)
        end
        gift.place = place
        local far = self:far()
        if far ~= nil and far > (if place == "stowed" then 200 else FAR) then
            self:put_away("left behind")
        end
    end
end

return Parcel
