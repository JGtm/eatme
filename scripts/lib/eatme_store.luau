-- EatMe: the groceries you keep at home. The game has a place for them in your inventory (and so in your save):
-- the inventory itself, then the box of your home, then its slot for groceries. Lucia and Jason see the same things in it (seen in game).

local B = require("eatme_base")
local L = require("eatme_words").later
local game, log = B.game, B.log

local Store = {}

local BOX, BOX_SLOT = 0x7B3E590A, 0x28E5E6DC -- the box, and where it hangs
local SLOT = 0xD140C7B7 -- slotid_safehouse_storage

export type Home = { inv: number, box: buffer, from: string }
export type Thing = { item: number, n: number, guid: buffer }

local function empty(guid: buffer): boolean
    for i = 0, 12, 4 do
        if buffer.readu32(guid, i) ~= 0 then
            return false
        end
    end
    return true
end

-- The box of the character you play, or nil and why.
function Store.home(): (Home?, string)
    local me = B.player()
    if me == nil then
        return nil, L("nobody is played")
    end
    local inv = game("inventory_of", me)
    if type(inv) ~= "number" or inv == -1 or inv == 0 then
        return nil, L("no inventory")
    end
    local ready = false
    for _, from in { "inventory_top", "inventory_root" } do -- as the game's own script: the inventory first, then the character
        local root, box = buffer.create(16), buffer.create(16)
        game(from, inv, root)
        if not empty(root) then
            ready = true
            if game("inventory_find", inv, root, BOX, BOX_SLOT, box) == true and not empty(box) then
                return { inv = inv, box = box, from = from }, ""
            end
        end
    end
    return nil, if ready then L("the game has no storage for this character yet") else L("the inventory is not ready")
end

-- What is in it.
function Store.list(home: Home): { Thing }
    local list = {}
    local n = game("inventory_count", home.inv, home.box, SLOT)
    if type(n) ~= "number" then
        return list
    end
    for i = 0, math.min(n, 200) - 1 do
        local rec = buffer.create(64)
        if game("inventory_child", home.inv, home.box, SLOT, i, rec) == true then
            local guid = buffer.create(16)
            buffer.copy(guid, 0, rec, 0, 16)
            table.insert(list, { item = buffer.readu32(rec, 0x10), n = buffer.readi32(rec, 0x30), guid = guid })
        end
    end
    return list
end
function Store.how_many(home: Home, item: number): (number, Thing?)
    local all, first = 0, nil :: Thing?
    for _, t in Store.list(home) do
        if t.item == item then
            all += t.n
            first = first or t
        end
    end
    return all, first
end

-- Both are asked for: the game does it a moment later. False when it says no.
function Store.add(home: Home, item: number, n: number): boolean
    local ok, said = B.store(1, home.inv, item, SLOT, home.box, n)
    log("storage: add %d of %08X: %s (%d)", n, item, if ok then "taken" else "refused", said)
    return ok
end
function Store.use(home: Home, item: number, n: number): boolean
    local _, thing = Store.how_many(home, item)
    if thing == nil then
        return false
    end
    local ok, said = B.store(2, home.inv, item, SLOT, thing.guid, n)
    log("storage: use %d of %08X: %s (%d)", n, item, if ok then "taken" else "refused", said)
    return ok
end

return Store
