-- EatMe: what the couriers write to you. Each one has a way of talking, always the same: polite, easy or in a hurry.

local Words = require("eatme_words")
local T, L = Words.t, Words.later

local Lines = {}

-- Everyone else is easy-going.
local MANNERS: { [string]: string } = {
    Andre = "polite", Gus = "polite", Hector = "polite", Marisol = "polite", Dolores = "polite", Janelle = "polite", Rosa = "polite",
    ["Big Rick"] = "hurry", Paulie = "hurry", Kyle = "hurry", Tammy = "hurry", ["Big Linda"] = "hurry", Brandi = "hurry",
}

local SAID: { [string]: { [string]: string } } = {
    way = { polite = L("Your order is with me. I'm on my way."), easy = L("Got your order. Be there in a bit!"),
        hurry = L("On my way. Don't make me wait.") },
    here = { polite = L("Good day! I have your order."), easy = L("Hey, I'm here!"),
        hurry = L("Here. Take it, I'm double-parked.") },
    blocked = { polite = L("I'm right outside. Could you come to me?"), easy = L("I'm outside! Coming?"),
        hurry = L("I'm outside. Hurry up.") },
    far = { polite = L("I can't get any closer. Could you come to me?"), easy = L("Where are you? I can't get any closer. Check your map."),
        hurry = L("This is as far as I go. I'm on your map.") },
    below = { polite = L("I'm by the elevator. Could you come down?"), easy = L("I'm by the elevator! Coming down?"),
        hurry = L("By the elevator. I'm not going up.") },
    last = { polite = L("I can only wait two more minutes."), easy = L("Two more minutes, then I eat it."),
        hurry = L("Two minutes. Then I'm gone.") },
}

function Lines.say(name: string, what: string): string
    local by = SAID[what]
    return T(by[MANNERS[name] or "easy"])
end

return Lines
