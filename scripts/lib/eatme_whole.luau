-- EatMe Whole: the subscription. The delivery is free, every other fee stays. Paid once for seven days of the game, never taken again by itself.

local B = require("eatme_base")
local Clock = require("eatme_clock")

local KEY = "whole"
local Whole = { PRICE = 15, DAYS = 7 }

local till, saved = 0, 0
do
    local kept = vise.storage.get(KEY)
    if type(kept) == "table" then
        till = if type(kept.till) == "number" then math.min(kept.till, Clock.now() + Whole.DAYS * Clock.DAY) else 0
        saved = if type(kept.saved) == "number" then math.max(0, math.floor(kept.saved)) else 0
    end
end
local function save()
    if vise.storage.set(KEY, { till = till, saved = saved }) ~= true then
        B.log_once("EatMe Whole could not be kept")
    end
end

function Whole.on(): boolean
    return Clock.now() < till
end
function Whole.left(): string
    return Clock.span(till - Clock.now())
end
-- $ of delivery you did not pay, since the first day.
function Whole.saved(): number
    return saved
end
function Whole.spared(fee: number)
    if fee > 0 then
        saved += fee
        save()
    end
end

-- Pays and starts. Says from where the money came, or nil when there is not enough.
function Whole.buy(): string?
    if Whole.on() then
        return nil
    end
    local from = B.pay(Whole.PRICE)
    if from ~= nil then
        till = Clock.now() + Whole.DAYS * Clock.DAY
        save()
        Clock.save()
        B.log("EatMe Whole: $%d from %s, %d days", Whole.PRICE, from, Whole.DAYS)
    end
    return from
end

return Whole
