-- EatMe: the game's days, counted by EatMe. Only time that is played counts: loading another save, earlier or later, adds nothing.
-- (The deals and EatMe Whole run on this. One day of the game is 48 minutes.)

local B = require("eatme_base")
local Words = require("eatme_words")

local Clock = { DAY = 1440 } -- in minutes of the game

local KEY = "clock"
local JUMP = 2 * Clock.DAY -- more than that at once is another save, not a nap
local total, last, wait, unsaved = 0, nil :: number?, 0, 0
do
    local kept = vise.storage.get(KEY)
    if type(kept) == "number" and kept >= 0 and kept < 1e9 then
        total = math.floor(kept)
    end
end

-- Minutes of the game played since EatMe was installed.
function Clock.now(): number
    return total
end

local function save()
    unsaved = 0
    if vise.storage.set(KEY, total) ~= true then
        B.log_once("the time could not be kept")
    end
end
Clock.save = save

function Clock.tick(dt: number)
    wait -= dt
    if wait > 0 then
        return
    end
    wait = 1
    local day, hour, minute = B.game("day"), B.game("hours"), B.game("minutes")
    if type(day) ~= "number" or type(hour) ~= "number" or type(minute) ~= "number" then
        return
    end
    local now = day * Clock.DAY + hour * 60 + minute
    local before = last
    last = now
    if before == nil then
        return
    end
    local by = now - before
    if by < -26 * Clock.DAY then -- a new month
        by = Clock.DAY - before % Clock.DAY + hour * 60 + minute
    end
    if by > 0 and by <= JUMP then
        total += by
        unsaved += by
        if unsaved >= 20 then
            save()
        end
    end
end

-- "3 days", "1 day", "5 h", "20 min"
function Clock.span(minutes: number): string
    local days = math.floor(minutes / Clock.DAY + 0.5)
    if minutes >= Clock.DAY * 0.9 then
        return Words.count(math.max(days, 1), "{n} day", "{n} days")
    elseif minutes >= 60 then
        return Words.t("{n} h", { n = math.floor(minutes / 60 + 0.5) })
    end
    return Words.t("{n} min", { n = math.max(1, math.floor(minutes)) })
end

return Clock
