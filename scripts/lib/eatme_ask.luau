--!strict
-- EatMe: what you can ask someone when you look at them (L2, LT or the right mouse button), at the bottom right with the game's own.
-- Made as the game makes the "Thank" of its scooter courier: a group on the ped, with a name, and one option for each button.
-- Call these in a tick only.

local B = require("eatme_base")
local Prompt = require("prompt_helpers")
local log = B.log

local Ask = {}

local GROUP = 0xE9046CE3 -- the kind of group the game puts on people
local TAG = 0x19A09EB4 -- the tag of its scooter courier's
-- The button of "Greet", then the one of "Insult": the game's two for people.
local BUTTONS = { 0xFA7CD27F, 0x7C4E820A }
local THIRD = 0xF0D89AC9 -- the one the game adds to these two when there are three things to ask
local REACH = 4 -- metres; the game's own courier can be thanked from 25
local NO_LOCK_ON = 255 -- PCF_DisableInteractionLockOnPrompts

export type Ask = { group: number, options: { number }, keys: { number }, labels: { number? }, old: number?, hello: number?, ped: string }

local function call(name: string, how: string, ...): (boolean, any)
    local ok, answer = pcall(vise.native.call, name, how, ...)
    if not ok then
        B.log_once("ask: %s: %s", name, tostring(answer))
    end
    return ok, answer
end

local function signed(h: number): number
    return if h >= 0x80000000 then h - 0x100000000 else h
end

local function key_of(words: string): number?
    local gui = vise.gameui
    if gui == nil or gui.text_key == nil then
        return nil
    end
    local ok, key = pcall(gui.text_key, words)
    return if ok and type(key) == "number" and key ~= 0 then key else nil
end

-- The words of one option; also later, when they change. The key before stays one change longer: the game may still be reading it.
function Ask.label(a: Ask, i: number, text: string)
    local id, key = a.options[i], key_of(text)
    if key == nil then
        Prompt.set_text(id, text)
        return
    end
    if a.old ~= nil then
        pcall(vise.gameui.text_key_release, a.old)
    end
    a.old, a.labels[i] = a.labels[i], key
    call("PLAYER::_SET_PLAYER_ACTION_PROMPT_LABEL", "i32,u32->", id, key)
    if a.old ~= nil then -- it is on the screen: a new name alone does not change what is read there
        Prompt.set_text(id, text)
    end
end

-- You said hello: once is enough.
function Ask.no_hello(a: Ask)
    if a.hello ~= nil then
        call("PLAYER::_UNREGISTER_STANDALONE_INTERACTION", "i32->", a.hello)
        a.hello = nil
    end
end

function Ask.remove(a: Ask)
    Ask.no_hello(a)
    for _, id in a.options do
        call("PLAYER::_UNREGISTER_STANDALONE_INTERACTION", "i32->", id)
    end
    if Ask.exists(a) then
        call("PLAYER::_UNREGISTER_INTERACTION_GROUP", "i32->", a.group)
    end
    for _, key in a.keys do
        pcall(vise.gameui.text_key_release, key)
    end
    for i in a.options do
        if a.labels[i] ~= nil then
            pcall(vise.gameui.text_key_release, a.labels[i])
        end
    end
    if a.old ~= nil then
        pcall(vise.gameui.text_key_release, a.old)
    end
end

function Ask.exists(a: Ask): boolean
    local ok, valid = call("PLAYER::_IS_INTERACTION_GROUP_VALID", "i32->b", a.group)
    return ok and valid == true
end

local function set_up(id: number, label: number)
    local how = buffer.create(24)
    buffer.writef32(how, 0, REACH)
    buffer.writeu32(how, 4, label)
    call("PLAYER::_SETUP_INTERACTION_PARAMETERS", "i32,buf->", id, how)
end

-- One or two things to ask, and "Greet" with them if you want it. Nil and why not when the game does not make them.
function Ask.show(ped: string, name: string, words: { string }, hello: boolean?): (Ask?, string?)
    call("PED::SET_PED_CONFIG_FLAG", "h,i32,b->", ped, NO_LOCK_ON, false)
    local ok, group = call("PLAYER::_REGISTER_INTERACTION_GROUP", "i32,v3,h,v3,b,b,i32,b,b->i32", signed(GROUP),
        0, 0, 0, ped, 0, 0, 0, true, false, 0, false, false)
    if not ok or type(group) ~= "number" or group == 0 then
        return nil, "the game made no group"
    end
    local a: Ask = { group = group, options = {}, keys = {}, labels = {}, old = nil, hello = nil, ped = ped }
    call("PLAYER::_ADD_INTERACTION_GROUP_FLAG", "i32,u32->", group, TAG)
    local called = key_of(name)
    if called ~= nil then
        table.insert(a.keys, called)
        call("0x095E71ED26659C90", "i32,u32->", group, called) -- the name of the group
    end
    for i, text in words do
        local made, id = call("PLAYER::_ADD_INTERACTION_OPTION", "i32,u32->i32", group, BUTTONS[i])
        if not made or type(id) ~= "number" or id == 0 then
            Ask.remove(a)
            return nil, "the game made no option " .. tostring(i)
        end
        table.insert(a.options, id)
        Ask.label(a, i, text)
        set_up(id, a.labels[i] or 0)
        if a.labels[i] == nil then
            Prompt.set_text(id, text)
        end
        call("PLAYER::_GRANT_INTERACTION", "i32->", id)
    end
    if hello then
        local made, id = call("PLAYER::_ADD_INTERACTION_OPTION", "i32,u32->i32", group, THIRD)
        if made and type(id) == "number" and id ~= 0 then
            local word = vise.joaat("INTERACT_GREET") -- the game's own word, in its language
            a.hello = id
            call("PLAYER::_SET_PLAYER_ACTION_PROMPT_LABEL", "i32,u32->", id, word)
            set_up(id, word)
            call("PLAYER::_GRANT_INTERACTION", "i32->", id)
        end
    end
    log("ask: %d on %s (group %d, hello: %s)", #a.options, name, group, tostring(a.hello ~= nil))
    return a, nil
end

-- Ask at every tick: which one was pressed, once for each press.
function Ask.pressed(a: Ask): number?
    local which = nil
    for i, id in a.options do
        if Prompt.pressed(id) then
            which = which or i
        end
    end
    return which
end

function Ask.said_hello(a: Ask): boolean
    return a.hello ~= nil and Prompt.pressed(a.hello)
end

-- You are looking at them with the button held.
function Ask.looking(a: Ask): boolean
    local ok, yes = call("PLAYER::IS_PLAYER_TARGETTING_ENTITY", "i32,h,b->b", 0, a.ped, false)
    return ok and yes == true
end

return Ask
