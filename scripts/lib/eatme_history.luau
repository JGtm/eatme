-- EatMe: the past orders, newest first. Only what was delivered and paid. Kept as text, one line per order: minute|total|spared|place|KEYxN,KEYxN

local B = require("eatme_base")
local Clock = require("eatme_clock")
local Words = require("eatme_words")
local T = Words.t

local KEY, TOTALS, MOST = "orders", "orders_all", 30

export type Past = { at: number, total: number, spared: number, place: string, list: { { key: string, n: number } } }

local History = {}
local list: { Past } = {}
local orders, spent = 0, 0

local function line_of(p: Past): string
    local things = {}
    for _, e in ipairs(p.list) do
        table.insert(things, e.key .. "x" .. e.n)
    end
    return string.format("%d|%d|%d|%s|%s", p.at, p.total, p.spared, p.place, table.concat(things, ","))
end
local function read_line(l: string): Past?
    local at, total, spared, place, things = string.match(l, "^(%d+)|(%d+)|(%d+)|([^|]+)|([%xx,]+)$")
    if at == nil then
        return nil
    end
    local p: Past = { at = tonumber(at) :: number, total = tonumber(total) :: number, spared = tonumber(spared) :: number, place = place :: string, list = {} }
    for key, n in string.gmatch(things :: string, "(%x%x%x%x%x%x%x%x)x(%d+)") do
        table.insert(p.list, { key = key, n = math.clamp(tonumber(n) :: number, 1, 99) })
    end
    return if #p.list > 0 then p else nil
end
do
    local kept = vise.storage.get(KEY)
    if type(kept) == "string" then
        for l in string.gmatch(kept, "[^\n]+") do
            local p = read_line(l)
            if p ~= nil and #list < MOST then
                table.insert(list, p)
            end
        end
    end
    local all = vise.storage.get(TOTALS)
    if type(all) == "table" then
        orders = if type(all.orders) == "number" then all.orders else 0
        spent = if type(all.spent) == "number" then all.spent else 0
    end
    orders = math.max(orders, #list)
end

function History.add(place: string, things: { { key: string, n: number } }, total: number, spared: number)
    table.insert(list, 1, { at = Clock.now(), total = total, spared = spared, place = place, list = things })
    while #list > MOST do
        table.remove(list)
    end
    orders += 1
    spent += total
    local lines = {}
    for _, p in ipairs(list) do
        table.insert(lines, line_of(p))
    end
    if vise.storage.set(KEY, table.concat(lines, "\n")) ~= true or vise.storage.set(TOTALS, { orders = orders, spent = spent }) ~= true then
        B.log_once("the past orders could not be kept")
    end
    Clock.save()
end

function History.list(): { Past }
    return list
end
-- How many orders, and how much, since the first one.
function History.totals(): (number, number)
    return orders, spent
end
function History.when(p: Past): string
    local ago = Clock.now() - p.at
    return if ago < 30 then T("Just now") elseif ago >= Clock.DAY * 0.9 and ago < Clock.DAY * 1.5 then T("Yesterday")
        else T("{time} ago", { time = Clock.span(ago) })
end

return History
