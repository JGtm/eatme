-- EatMe: a bag or a box straight into your arms, with nobody to hand it over: at a store's till, or when the delivery is instant.
-- Made as the courier's is, then taken with the game's own way of carrying it. (The game's item factory never makes these: it answered
-- -1 each time.) Then it is yours like any other, see eatme_parcel.

local B = require("eatme_base")
local Parcel = require("eatme_parcel")
local game = B.game

local Give = {}
type Job = {
    parcel: any, step: string, t: number, all: number, me: any, model: string, at: B.Spot, old: any, it: any,
    done: (number) -> (), failed: (string) -> (),
}
local now = nil :: Job?

local function alive(e: any): boolean
    return e ~= nil and vise.native.handle_valid(e) and game("exists", e) == true
end

function Give.busy(): boolean
    return now ~= nil
end

-- done: how long it took (s). failed: why. Exactly one of them is called, once.
function Give.start(parcel: any, me: any, done: (number) -> (), failed: (string) -> ()): boolean
    if now ~= nil then
        return false
    end
    local kind = parcel.kind
    local x, y, z = game("offset", me, kind.side, kind.ahead, 0)
    if type(x) ~= "number" then
        return false
    end
    local model = vise.mm3_64(kind.model)
    game("model_ask", model)
    game("carry_ask", kind.carry, me)
    now = { parcel = parcel, step = "make", t = 0, all = 0, me = me, model = model, at = { x = x, y = y, z = z }, old = nil, it = nil,
        done = done, failed = failed }
    return true
end

local function near(g: Job): any
    for _, mission in { true, false } do
        local h = game("near_object", g.at.x, g.at.y, g.at.z, 1.5, g.model, 0, mission)
        if alive(h) then
            return h
        end
    end
    return nil
end

local function over(g: Job, why: string?)
    now = nil
    game("model_free", g.model)
    if why ~= nil then
        if alive(g.it) then
            game("delete_object", buffer.fromstring(g.it))
        end
        g.failed(why)
    end
end

function Give.tick(dt: number)
    local g = now
    if g == nil then
        return
    end
    local kind = g.parcel.kind
    g.t += dt
    g.all += dt
    if B.player() ~= g.me or game("mission") == true then
        over(g, "you are somebody else, or a mission starts")
    elseif g.step == "make" then
        if game("model_here", g.model) == true then
            g.old = near(g)
            if game("make_object", g.model, g.at.x, g.at.y, g.at.z, true) == 1 then
                g.step, g.t = "come", 0
            end
        end
        if g.step == "make" and g.t > 3 then
            over(g, "the game would not make one")
        end
    elseif g.step == "come" then
        local h = near(g)
        if h ~= nil and h ~= g.old then
            g.it, g.step, g.t = h, "load", 0
            game("keep_entity", h, true, true)
            game("carry_flag", h, Parcel.HIS_FLAGS, false)
            game("carry_flag", h, Parcel.YOUR_FLAGS, true)
        elseif g.t > 4 then
            over(g, "it never came")
        end
    elseif g.step == "load" then
        if not alive(g.it) then
            over(g, "it is gone")
        elseif game("carry_here", kind.carry, g.me) == true or g.t > 2 then
            game("carry", g.it, kind.carry, g.me, kind.hand, 0)
            g.step, g.t = "given", 0
        end
    elseif not alive(g.it) then
        over(g, "it is gone")
    elseif game("held_by", g.it, g.me) == true then
        g.parcel:together()
        g.parcel:own(g.it, g.me, "in your arms")
        over(g, nil)
        g.done(g.all)
    elseif g.t > 3 then
        over(g, "the game did not give it to you")
    end
end

function Give.close()
    local g = now
    now = nil
    if g ~= nil and alive(g.it) then
        game("delete_object", buffer.fromstring(g.it))
    end
end

return Give
