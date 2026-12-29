-- EatMe: the fridge. The game's own one at the hotel now shows what you keep at home: eatme_screen.asi changes its sheet when the
-- game sets it up, and writes "x 2" after each name. In the fridges of Homestead (0.2) it adds what you have as rows of its own; the later ones show
-- what the game keeps at home by themselves, and only your groceries are put in when you open them.
-- Here: what is at home is told to the plugin.

local B = require("eatme_base")
local Store = require("eatme_store")
local Shelves = require("eatme_shelves")
local Back = require("eatme_putback")
local Arm = require("eatme_arm")
local Crate = require("eatme_crate")
local Goods = require("eatme_goods")
local Words = require("eatme_words")
local T, L = Words.t, Words.later
local game, log, notice = B.game, B.log, B.notice

local Fridge = {}

-- Things the game itself puts in a home's fridge, and takes out of it when you drink them.
local BEER, WATER, SODA = 0x644970A6, 0x69BC5388, 0xF1141769
local NAMES: { [number]: string } = { [BEER] = L("Pindayho Beer"), [WATER] = L("Rainé Water"), [SODA] = L("Sprunk Fuel Soda") }

type Want = { item: number, was: number, step: number, t: number, inv: number, bottle: any, pack: boolean }
-- Groceries going from the box to the shelves, one kind at a time: asked to the game, counted, seen on the shelf when the hand is there.
type Stock = { list: { Crate.Line }, i: number, t: number, all: number, moved: number, item: number, n: number, was: number, step: string, arm: boolean, there: boolean }
-- All of it thrown away: one kind at a time, each counted before the next.
type Wipe = { inv: number, item: number?, n: number, was: number, t: number, gone: number, single: boolean, stuck: { [number]: boolean } }
local REACHES = 5 -- one reach a kind, the others follow at once
local AT_ONCE = 24 -- of one kind: the plugin asks the game for no more (27 beers would never go in, seen in game)
local STOCK_LATEST, REFUSED, QUIET = 13, 2, 0.35 -- s: all of it (the plugin waits 15); one kind not counted; one kind without the arm
-- The groceries that can go in the fridge now, whether what carries them is in your arms, and why the others can't ("trunk", "ground").
Fridge.serve = function(_item: number) end -- something the mod keeps was picked in the fridge: the main file hands it over
Fridge.on = function(): boolean return true end -- off: the fridges are the game's, what you have at home stays there
Fridge.lots = function(): ({ any }, boolean, string?) return {}, false, nil end -- the main file says it
local function at_hand(): number
    local n = 0
    for _, lot in Fridge.lots() do
        n += lot:count()
    end
    return n
end
local now = { stock = nil :: Stock?, t = 0, inv = 0, why = "", turn = 0, said = "", opened = nil :: number?, total = nil :: { [number]: number }?, open = false, words = nil :: string?, hand = 0, picked = nil :: number?, list = false, off = false, want = nil :: Want?, wipe = nil :: Wipe? }

local function said(item: number, n: number): string
    local name = NAMES[item] or string.format("%08X", item)
    return if n > 0 then T("{dish} x{n} at home.", { dish = T(name), n = n }) else T("No {dish} left at home.", { dish = T(name) })
end

-- True when it is turned off, once nothing is going on at the fridge any more. The plugin then leaves every fridge alone ("-").
local function resting(dt: number): boolean
    if Fridge.on() then
        if now.off then
            now.off, now.t, now.inv = false, 0, 0
            log("fridge: on")
        end
        return false
    elseif not now.off then
        if now.list or now.stock ~= nil or now.want ~= nil or Back.leaving() or Back.going() ~= nil then
            return false
        end
        now.off, now.t = true, 0
        now.said, now.total, now.words = "", nil, nil
        Shelves.show_all()
        log("fridge: off, as the game has it")
    end
    Back.tick(dt, false) -- the arm also takes the shopping to its bag
    now.t -= dt
    if now.t <= 0 then
        now.t = 2
        B.at_home("-")
    end
    return true
end


-- Throws away all that the one you play keeps at home, and what the mod keeps for the game. What to tell you now; the rest follows.
function Fridge.empty(): string
    if game("mission") == true then
        return T("Not during a mission.")
    elseif now.wipe ~= nil or now.stock ~= nil or now.want ~= nil or now.list or Back.going() ~= nil then
        return T("One moment, the fridge is busy.")
    end
    local cold, home, why = Crate.cold:count(), Store.home()
    if cold == 0 and (home == nil or #Store.list(home) == 0) then
        if home == nil then
            log("storage: %s", why)
        end
        return if home == nil then T("No storage at home yet.") else T("Already empty. Like your heart.")
    end
    Crate.cold:clear()
    now.t = 0
    log("fridge: to be emptied, %d things kept by the mod are gone", cold)
    if home ~= nil then
        now.wipe = { inv = home.inv, item = nil, n = 0, was = 0, t = 0, gone = cold, single = false, stuck = {} }
    end
    return T("Emptying the fridge.")
end

local function wipe(dt: number)
    local w = now.wipe
    if w == nil then
        return
    end
    w.t += dt
    local home = Store.home()
    if home == nil or home.inv ~= w.inv then -- a save is loaded, or you play the other one: not theirs
        now.wipe = nil
        log("fridge: no longer the same home, emptied of %d things", w.gone)
        return
    end
    if w.item ~= nil then
        local n = Store.how_many(home, w.item)
        if n > w.was - w.n and w.t <= REFUSED then
            return
        elseif n < w.was then
            w.gone += w.was - n
        elseif w.n > 1 then
            w.single = true -- not that many at once: one by one
        else
            w.stuck[w.item] = true
        end
        w.item = nil
    end
    local left = 0
    for _, thing in Store.list(home) do
        if w.stuck[thing.item] then
            left += thing.n
        else
            w.item, w.t, w.was = thing.item, 0, (Store.how_many(home, thing.item))
            w.n = if w.single then 1 else math.clamp(thing.n, 1, AT_ONCE)
            if not Store.use(home, thing.item, w.n) then
                w.t = REFUSED + 1 -- seen at the next turn
            end
            return
        end
    end
    now.wipe, now.t = nil, 0
    log("fridge: emptied of %d things, %d could not go", w.gone, left)
    notice(if left == 0 then T("Fridge emptied: {n} gone.", { n = w.gone }) else T("{n} gone, the game kept {left}.", { n = w.gone, left = left }))
end

Back.at_fridge = function(): boolean
    return now.list
end

function Fridge.close()
    Back.close()
    Shelves.show_all()
end

-- The bottle in hand goes back: asked to the game first, put on the shelf once it is counted. An opened pack goes back as the bottles that
-- are left in it. What the game has no place for goes back at once: the mod counts it.
local function put_back(held: any)
    local bottle, item, n = held.entity, held.item, 1
    local cold = Goods.cold_of[item] or (if Goods.cold[item] ~= nil then item else nil)
    if cold ~= nil then
        Crate.cold:put(cold, 1)
        log("fridge: %s is back, %d of them", Goods.cold[cold].name, Crate.cold.inside[string.format("%08X", cold)] or 0)
        now.t = 0
        now.open = Back.put(bottle, cold, (Shelves.place(cold, 1))) or now.open
        return
    elseif held.left ~= nil then
        item, n = Goods.packs[item], held.left
        log("fridge: an opened pack goes back, %d bottles", n)
    end
    local home, why = Store.home()
    if home == nil then
        notice(T("No storage at home ({why}).", { why = T(why) }))
        return
    end
    local was = Store.how_many(home, item)
    if Store.add(home, item, n) then
        now.want = { item = item, was = was, step = n, t = 0, inv = home.inv, bottle = bottle, pack = held.left ~= nil }
        now.t = 0.1
    else
        notice(T("The fridge would not take it."))
    end
end

-- All of it is put away: never the same words twice in a row.
local DONE = {
    L("Groceries put away."), L("Groceries put away. Everything has its place."), L("All put away. Now, what's for dinner?"),
    L("Groceries put away. The fridge looks better already."), L("All put away. You've earned a snack."),
    L("Groceries put away. You're set for a while."), L("All put away, and nothing got squashed."),
    L("Groceries put away. That was quick!"), L("Groceries put away. Adult life has its small victories."),
    L("All put away. A proper grown-up's fridge!"),
}
local last_done = 0
local function well_done(): string
    local i = math.random(#DONE - 1)
    last_done = if i >= last_done and last_done > 0 then i + 1 else i
    return T(DONE[last_done])
end

-- Next kind of the box, or the end: the door shuts, and what the game would not take stays in the box.
local function next_kind(s: Stock)
    s.i += 1
    local line, home = s.list[s.i], Store.home()
    if line == nil or home == nil or s.all > STOCK_LATEST - 2 then
        now.stock = nil
        local left = Crate.count()
        log("groceries: %d put away in %.1f s, %d left", s.moved, s.all, left)
        notice(if s.moved == 0 then T("The fridge would not take it.") elseif left == 0 then well_done()
            else T("{n} put away, {left} still to go.", { n = s.moved, left = left }))
        return
    end
    s.item, s.n, s.t, s.step, s.there, s.was = line.item, line.n, 0, "ask", false, (Store.how_many(home, line.item))
    if Goods.cold[line.item] ~= nil then -- the game has no place for it: the mod keeps it
        s.was = Crate.cold.inside[string.format("%08X", line.item)] or 0
        line.from:put(line.item, -line.n)
        Crate.cold:put(line.item, line.n)
        s.moved += line.n
        s.step = "counted"
        now.t = 0
        log("groceries: %d of %s in the fridge, kept by the mod", line.n, Goods.cold[line.item].name)
    elseif not Store.add(home, line.item, line.n) then
        s.step = "refused"
        return
    end
    local me = B.player()
    local _, arms = Fridge.lots()
    s.arm = me ~= nil and s.i <= REACHES and not arms and Arm.start(me, nil, (Shelves.place(line.item, s.was + line.n)))
end
local function stock(dt: number, there: boolean)
    local s = now.stock
    if s == nil then
        return
    end
    s.t += dt
    s.all += dt
    s.there = s.there or there or (not s.arm and s.t > QUIET)
    if s.step == "ask" then
        local home = Store.home()
        local got = if home ~= nil then Store.how_many(home, s.item) - s.was else 0
        if got >= s.n or (s.t > REFUSED and got > 0) then
            -- out of the box the moment the game has it: never twice, never lost
            got = math.min(got, s.n)
            s.list[s.i].from:put(s.item, -got)
            s.moved += got
            s.step = "counted"
            now.t = 0
            log("groceries: %d of %08X at home after %.1f s", got, s.item, s.t)
        elseif s.t > REFUSED then
            log("groceries: %08X was not counted after %.1f s", s.item, s.t)
            s.step = "refused"
        end
    end
    if s.step ~= "ask" and (s.there or s.step == "refused") and not Arm.busy() and s.t > QUIET then
        next_kind(s)
    end
end
-- The door is not shut yet.
function Fridge.leaving(): boolean
    return Back.leaving()
end
function Fridge.stocking(): boolean
    return now.stock ~= nil
end
-- What our row says when nothing is in hand.
local function groceries(): string?
    if Crate.count() == 0 or now.stock ~= nil or now.wipe ~= nil or game("mission") == true then
        return nil
    end
    local n = at_hand()
    return if n > 0 then T("Put Away Groceries x{n}", { n = n }) else nil
end

-- All that is at hand goes in, one kind after the other.
local function put_away()
    log("groceries: %d things to put away", at_hand())
    local list = {}
    for _, lot in Fridge.lots() do
        for _, line in lot:list() do
            for from = 0, line.n - 1, AT_ONCE do
                table.insert(list, { item = line.item, n = math.min(AT_ONCE, line.n - from), from = line.from })
            end
        end
    end
    local s: Stock = { list = list, i = 0, t = 0, all = 0, moved = 0, item = 0, n = 0, was = 0, step = "", arm = false, there = false }
    now.stock = s
    next_kind(s)
end

-- The plugin hears what is at home and in hand, and answers what happened at the fridge.
local function tell()
    local words = now.words
    if words == nil then
        return
    end
    local held = if now.want == nil then Back.ready() else nil
    local opener = held ~= nil and held.left ~= nil
    local row = if opener then T("Put Back Open Pack x{n}", { n = (held :: any).left }) elseif held == nil and now.want == nil then groceries() else nil
    if game("mission") == true then -- the fridge of a house is then the game's: nothing leaves it
        words ..= if words == "" then "!" else "\n!"
    end
    local opened, picked, list, which, theirs = B.at_home(words, if held ~= nil and not opener then held.item else nil, if row ~= nil then Words.cut(row, 100) else nil)
    if opened == nil then
        return
    end
    if now.opened ~= nil and opened > now.opened then
        local _, kinds = string.gsub(words, "%x\t%d", "")
        log("fridge: opened, %d kinds of things in it", kinds)
        now.open = not theirs
        local _, _, why = Fridge.lots()
        if theirs and groceries() ~= nil then -- Homestead shows what the game keeps at home, but has no row for this: done at once
            log("fridge: Homestead's own list, the groceries go in by themselves")
            put_away()
        end
        if at_hand() == 0 and why ~= nil then
            notice(if why == "trunk" then T("Your groceries are in the trunk.") else T("Your groceries are not here. Bring them to the fridge."))
        end
    end
    if list ~= now.list then
        log("fridge: its list is %s", if list then "open" else "closed")
    end
    local put = now.picked ~= nil and picked > now.picked
    now.opened, now.picked, now.list = opened, picked, list
    if put and which ~= 0 then
        Back.picked()
        log("fridge: %08X picked, kept by the mod", which)
        Fridge.serve(which)
    elseif put and held == nil and row ~= nil then
        log("fridge: groceries picked, %d things", at_hand())
        Back.picked(STOCK_LATEST)
        put_away()
    elseif put then
        Back.picked()
        log('fridge: "Put Back" picked%s', if held ~= nil then "" else ", but nothing in hand can go back")
        if held ~= nil then
            put_back(held)
        end
    end
end

-- With a bottle in hand or the list open, it is told more often: the row must be there when you look.
local function follow(dt: number)
    now.hand -= dt
    if now.hand <= 0 and (now.list or now.stock ~= nil or Back.ready() ~= nil) then
        now.hand = 0.1
        tell()
    end
end

-- What the shelves show: a bottle still in the hand is not there yet.
local function on_shelves(): { [number]: number }?
    local going, some = Back.going()
    local total = now.total
    local s = now.stock
    if s ~= nil and total ~= nil and s.step ~= "" and not s.there then -- counted, but the hand is not there yet
        local shelf = table.clone(total)
        shelf[s.item] = math.min(shelf[s.item] or 0, s.was)
        return shelf
    end
    if going == nil or total == nil then
        return total
    end
    local shelf = table.clone(total)
    shelf[going] = math.max(0, (shelf[going] or 0) - some)
    return shelf
end

function Fridge.tick(dt: number)
    wipe(dt)
    if resting(dt) then
        return
    end
    Shelves.tick(dt, on_shelves(), now.open)
    now.open = Back.tick(dt, now.stock ~= nil or (now.want ~= nil and now.want.bottle ~= nil)) -- it has just come to the shelf: seen there at once
    stock(dt, now.open)
    follow(dt)
    now.t -= dt
    local want = now.want
    if want ~= nil then
        want.t += dt
    end
    if now.t > 0 then
        return
    end
    now.t = if want ~= nil or now.stock ~= nil then 0.1 else 0.5
    local home, why = Store.home()
    if home == nil then
        if why ~= now.why then
            now.why = why
            log("storage: %s", why)
        end
        now.inv, now.want, now.stock, now.said, now.total, now.words, now.list = 0, nil, nil, "", nil, nil, false
        B.at_home("")
        now.t = 2
        return
    end
    local list = Store.list(home)
    local total, order = {} :: { [number]: number }, {} :: { number }
    for _, t in list do
        if total[t.item] == nil then
            table.insert(order, t.item)
        end
        total[t.item] = (total[t.item] or 0) + t.n
    end
    now.total = table.clone(total)
    if home.inv ~= now.inv then -- the game starts, a save is loaded, or you play the other one
        now.inv, now.why, now.want, now.stock, now.said = home.inv, "", nil, nil, "?"
        want = nil
        log("storage: inventory %08X, found under %s, %d kinds of things at home", bit32.band(home.inv, 0xFFFFFFFF), home.from, #list)
    end

    -- the plugin needs the numbers before the fridge is opened
    local lines = {}
    for _, item in order do
        table.insert(lines, string.format("%08X\t%d", item, total[item]) .. (if Goods.names[item] ~= nil then "\t" .. Words.cut(T(Goods.names[item]), 80) else ""))
    end
    for _, line in Crate.cold:list() do
        local cold = Goods.cold[line.item]
        if cold ~= nil then
            table.insert(lines, string.format("*%08X\t%d\t%s", line.item, line.n, Words.cut(T(cold.name), 80)))
            now.total[line.item] = (now.total[line.item] or 0) + line.n
        end
    end
    local words = table.concat(lines, "\n")
    if words ~= now.said then
        now.said = words
        log("storage: at home now: %s", if words == "" then "nothing" else (string.gsub(string.gsub(string.gsub(words, "\t(%d+)", " x %1"), "\t", " "), "\n", ", ")))
    end
    now.words = words
    tell()

    if want ~= nil then
        local n = total[want.item] or 0
        if n == want.was + want.step then
            log("storage: %08X, %d -> %d after %.1f s", want.item, want.was, n, want.t)
            if want.bottle ~= nil then
                now.open = Back.put(want.bottle, want.item, (Shelves.place(want.item, n)), want.step) or now.open
                if want.pack then
                    notice(T("Opened pack: {n} left on the shelf.", { n = want.step }))
                end
            else
                notice(said(want.item, n))
            end
            if want.step > 0 and want.bottle == nil then
                now.turn += 1
            end
            now.want = nil
        elseif want.t > (if want.bottle ~= nil then 2.5 else 5) then
            log("storage: %08X, still %d after %.1f s, wanted %d", want.item, n, want.t, want.was + want.step)
            notice(if want.bottle ~= nil then T("The fridge would not take it.") else T("The game took the order but did nothing. {next}", { next = said(want.item, n) }))
            now.want = nil
        end
    end
end

return Fridge
