-- EatMe: the deals. One at a time, at one place, at random. One per order; once used, the next one comes three days later (of the game).

local B = require("eatme_base")
local Clock = require("eatme_clock")
local Words = require("eatme_words")
local T = Words.t

local KEY = "deal"
local LIVES = 2 * Clock.DAY -- how long a deal waits for you
local REST = 3 * Clock.DAY -- after one was used
local GIFT_FROM, OFF_FROM, OFF = 20, 25, 0.25 -- $ of food for the free dish, $ of food for the discount, the discount

export type Kind = "two" | "gift" | "off" -- buy one get one, a free dish, a discount
export type Deal = { kind: Kind, place: string, key: string, name: string, dies: number }
export type Dish = { name: string, price: number, key: string }
export type Place = { name: string, dishes: { Dish } }
-- What it does to one basket. off: $ of the free one, never counted in the food; cut: $ taken from the food; key: the dish with a free one;
-- extra: a free dish on top; say: the line under the basket
export type Cut = { on: boolean, off: number, cut: number, key: string?, extra: Dish?, word: string, say: string? }

local Deals = {}
Deals.on = function(): boolean return true end -- said by the main file
local live, next_at, last_place = nil :: Deal?, 0, ""

local function save()
    local d = live
    local kept: { [string]: any } = { next = next_at, last = last_place }
    if d ~= nil then
        kept.kind, kept.place, kept.key, kept.name, kept.dies = d.kind, d.place, d.key, d.name, d.dies
    end
    if vise.storage.set(KEY, kept) ~= true then
        B.log_once("the deal could not be kept")
    end
end

local function find(places: { Place }, name: string, key: string): Dish?
    for _, p in ipairs(places) do
        if p.name == name then
            for _, d in ipairs(p.dishes) do
                if d.key == key then
                    return d
                end
            end
        end
    end
    return nil
end

-- What was kept, unless the menus changed since.
function Deals.load(places: { Place })
    local kept = vise.storage.get(KEY)
    if type(kept) ~= "table" then
        return
    end
    -- Never further than the longest wait: a file from elsewhere cannot stop the deals.
    next_at = if type(kept.next) == "number" then math.clamp(kept.next, 0, Clock.now() + REST + Clock.DAY) else 0
    last_place = if type(kept.last) == "string" then kept.last else ""
    local known = kept.kind == "two" or kept.kind == "gift" or kept.kind == "off"
    if known and type(kept.place) == "string" and type(kept.key) == "string" and type(kept.dies) == "number" then
        local dish = find(places, kept.place, kept.key)
        if dish ~= nil then
            live = { kind = kept.kind, place = kept.place, key = kept.key, name = dish.name, dies = math.min(kept.dies, Clock.now() + LIVES) }
        end
    end
end

function Deals.live(): Deal?
    return if Deals.on() then live else nil
end
function Deals.at(place: string): Deal?
    local d = Deals.live()
    return if d ~= nil and d.place == place then d else nil
end

-- What it says on the pages: the offer, then the small line.
function Deals.words(d: Deal): (string, string)
    if d.kind == "two" then
        return T("Buy one, get one"), T(d.name)
    elseif d.kind == "gift" then
        return T("Free {dish}", { dish = T(d.name) }), T("from ${from} of food", { from = GIFT_FROM })
    end
    return T("{off}% off", { off = OFF * 100 }), T("from ${from} of food", { from = OFF_FROM })
end
-- The same in one line, when it comes.
function Deals.news(d: Deal): string
    local with = { place = d.place, dish = T(d.name), off = OFF * 100 }
    return if d.kind == "two" then T("EatMe deal: buy one {dish}, get one at {place}.", with)
        elseif d.kind == "gift" then T("EatMe deal: free {dish} at {place}.", with) else T("EatMe deal: {off}% off at {place}.", with)
end

local KINDS: { Kind } = { "two", "gift", "off" }
local function make(places: { Place })
    local place = places[math.random(#places)]
    while place.name == last_place and #places > 1 do
        place = places[math.random(#places)]
    end
    local kind = KINDS[math.random(#KINDS)]
    local fit = {}
    for _, d in ipairs(place.dishes) do -- nobody gives a $122 burger away
        if d.price <= (if kind == "gift" then 10 else 25) then
            table.insert(fit, d)
        end
    end
    local dish = if #fit > 0 then fit[math.random(#fit)] else place.dishes[1]
    live = { kind = kind, place = place.name, key = dish.key, name = dish.name, dies = Clock.now() + LIVES }
    last_place = place.name
    save()
    B.log("deal: %s, %s at %s, for two days", kind, dish.name, place.name)
end

-- True when a new deal has just come.
function Deals.tick(places: { Place }): boolean
    local now = Clock.now()
    if not Deals.on() then
        return false
    elseif live ~= nil then
        if now >= live.dies then
            B.log("deal: over, not used (%s at %s)", live.kind, live.place)
            live, next_at = nil, now + math.random(Clock.DAY // 2, Clock.DAY)
            save()
        end
        return false
    elseif now < next_at then
        return false
    end
    make(places)
    return true
end


-- What it does to this basket. The free one is one of those you picked: the price does not go up with it. One per order.
-- Only a gift you did not pick yourself comes on top (extra).
function Deals.apply(place: Place?, n: { [string]: number }, food: number): Cut?
    local d = if place ~= nil then Deals.at(place.name) else nil
    local dish = if d ~= nil then find({ place :: Place }, d.place, d.key) else nil
    if d == nil or dish == nil then
        return nil
    end
    local mine = n[d.key] or 0
    if d.kind == "off" then
        local ok = food >= OFF_FROM
        return { on = ok, off = 0, cut = if ok then math.floor(food * OFF + 0.5) else 0, word = T("{off}% off", { off = OFF * 100 }),
            say = if ok then nil else T("${more} more for {off}% off.", { more = OFF_FROM - food, off = OFF * 100 }) }
    end
    local price = dish.price
    local given = if mine > (if d.kind == "two" then 2 else 1) then T("1 is free. One per order.") else T("1 {dish} is free.", { dish = T(dish.name) })
    if d.kind == "gift" then
        local rest = food - (if mine > 0 then price else 0) -- the $20 are without the free one
        local ok = rest >= GIFT_FROM
        local yours = ok and mine > 0
        return { on = ok, off = if yours then price else 0, cut = 0, key = if yours then d.key else nil, extra = if ok and not yours then dish else nil,
            word = T("Free dish"), say = if yours then given elseif ok then nil else T("${more} more for a free {dish}.", { more = GIFT_FROM - rest, dish = T(dish.name) }) }
    end
    local ok = mine >= 2
    return { on = ok, off = if ok then price else 0, cut = 0, key = if ok then d.key else nil, word = T("Buy one, get one"),
        say = if ok then given elseif mine == 1 then T("One more {dish} is free.", { dish = T(dish.name) }) else T("Add 2 {dish}, pay 1.", { dish = T(dish.name) }) }
end

-- Paid and delivered with it.
function Deals.used()
    -- "live" can be over by now, or already another one: ordered with a deal is three days without, all the same.
    B.log("deal: used (%s), the next one in three days", if live ~= nil then string.format("%s, %s at %s", live.kind, live.name, live.place) else "just over")
    live, next_at = nil, Clock.now() + REST + math.random(0, Clock.DAY // 2)
    save()
end

return Deals
