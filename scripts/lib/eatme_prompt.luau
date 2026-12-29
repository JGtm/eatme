--!strict
-- EatMe: one of the game's own commands, at the bottom right of the screen with the others and with the game's picture of the button.
-- (prompt_helpers makes the other kind: the ones that float on a thing in the world.)
-- Call these in a tick only.

local B = require("eatme_base")

local Command = {}

-- INPUT_CONTEXT_Y: the button of the game's doors, tills and cars. "Y" on a controller; the game shows the key when you play with a keyboard.
local ACTION = 0xD51B784F
-- INPUT_FRONTEND_NAV_LEFT and INPUT_FRONTEND_Y, for the app: not among the actions the page holds back from the phone.
-- (INPUT_FRONTEND_NAV_RIGHT, 0x08BD758C, was taken by the game but not seen on the screen in a command of its own.)
Command.LEFT, Command.RIGHT, Command.Y = 0x877F1027, 0x08BD758C, 0x7C0162C0

export type Command = { id: number, key: number }

local function call(name: string, how: string, ...): (boolean, any)
    return pcall(vise.native.call, "HUD::" .. name, how, ...)
end

local function let_go(key: number)
    pcall(vise.gameui.text_key_release, key)
end

-- Shows it, or gives nil and why not. Without an action: the button of the doors. A second one: both buttons, for the same words.
function Command.show(words: string, action: number?, second: number?): (Command?, string?)
    local gui = vise.gameui
    if gui == nil or gui.text_key == nil then
        return nil, "no words of ours in this VISE"
    end
    local ok, key, why = pcall(gui.text_key, words)
    if not ok or type(key) ~= "number" or key == 0 then
        return nil, "no key for the words: " .. tostring(if ok then why else key)
    end
    local made, id = call("_UI_PROMPT_REGISTER_BEGIN", "->i32")
    if not made or type(id) ~= "number" or id == 0 then
        let_go(key)
        return nil, "the game made none: " .. tostring(id)
    end
    -- Types 7 and 17: what the game's own "Leave" uses. It then shows wherever you are.
    for _, step in ipairs({
        { "_UI_PROMPT_SET_TYPE", "i32,i32->", 7 },
        { "_UI_PROMPT_SET_TYPE", "i32,i32->", 17 },
        { "_UI_PROMPT_SET_CONTROL_ACTION", "i32,u32->i32", action or ACTION },
        { "_UI_PROMPT_SET_STANDARD_MODE", "i32,i32->", 0 },
        { "UI_PROMPT_SET_TEXT", "i32,u32->", key },
        { "_UI_PROMPT_END_REGISTRATION", "i32->" },
    } :: { { any } }) do
        local done, err
        if step[3] ~= nil then
            done, err = call(step[1], step[2], id, step[3])
        else
            done, err = call(step[1], step[2], id)
        end
        if not done then
            call("_UI_PROMPT_DELETE", "i32->", id)
            let_go(key)
            return nil, step[1] .. ": " .. tostring(err)
        end
        if second ~= nil and step[1] == "_UI_PROMPT_SET_CONTROL_ACTION" then -- without it, the first button is still there
            local put, place = call(step[1], "i32,u32->i32", id, second)
            B.log_once("command: %s, second button: %s", words, if put then "place " .. tostring(place) .. " (4: refused)" else tostring(place))
        end
    end
    local asked, on = call("_UI_PROMPT_IS_PROMPT_ENABLED", "i32->b", id)
    B.log_once("command: %s, given to the game (enabled: %s)", words, tostring(if asked then on else "?"))
    return { id = id, key = key }, nil
end

-- The game still has it.
function Command.exists(c: Command): boolean
    local ok, valid = call("_UI_PROMPT_IS_VALID", "i32->b", c.id)
    return ok and valid == true
end

-- Ask at every tick: the game says yes once for each press.
function Command.pressed(c: Command): boolean
    local ok, yes = call("_UI_PROMPT_IS_JUST_PRESSED", "i32->b", c.id)
    return ok and yes == true
end

function Command.remove(c: Command)
    if Command.exists(c) then
        call("_UI_PROMPT_DELETE", "i32->", c.id)
    end
    let_go(c.key)
end

return Command
