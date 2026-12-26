-- EatMe: the groceries you have and that are not in your fridge yet. Kept between two sessions. Two lots: those a courier brought, in their
-- box, and those you bought yourself, in your shopping bag. The box and the bag are only what carries them.
-- A third lot is in your fridge already: what the game itself has no place for at home (see cold in eatme_goods).

local log_once = require("eatme_base").log_once

export type Line = { item: number, n: number, from: any }

local MOST = 99
local Lot = {}
Lot.__index = Lot

local function open(key: string): any
    local lot = setmetatable({ key = key, inside = {} :: { [string]: number } }, Lot)
    local kept = vise.storage.get(key)
    if type(kept) == "table" then
        for k, n in pairs(kept) do
            if type(k) == "string" and string.match(k, "^%x%x%x%x%x%x%x%x$") ~= nil and type(n) == "number" and n >= 1 then
                lot.inside[k] = math.min(math.floor(n), MOST)
            end
        end
    end
    return lot
end

-- n more of a product, or less when n is below zero.
function Lot:put(item: number, n: number)
    local key = string.format("%08X", item)
    local now = math.clamp((self.inside[key] or 0) + n, 0, MOST)
    self.inside[key] = if now > 0 then now else nil
    if vise.storage.set(self.key, self.inside) ~= true then
        log_once("the groceries could not be kept")
    end
end

function Lot:clear()
    table.clear(self.inside)
    if vise.storage.set(self.key, self.inside) ~= true then
        log_once("the groceries could not be kept")
    end
end

function Lot:count(): number
    local all = 0
    for _, n in pairs(self.inside) do
        all += n
    end
    return all
end

function Lot:list(): { Line }
    local list: { Line } = {}
    for k, n in pairs(self.inside) do
        table.insert(list, { item = tonumber(k, 16) :: number, n = n, from = self })
    end
    table.sort(list, function(a, b) return a.item < b.item end)
    return list
end

local Crate = { box = open("crate"), bag = open("shopping"), cold = open("cold") }

-- Not in the fridge yet.
function Crate.count(): number
    return Crate.box:count() + Crate.bag:count()
end

return Crate
