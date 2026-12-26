-- EatMe: what the stores sell that you can take home. Data only.
-- home: what it becomes in your fridge, and how many (the store and the fridge do not use the same item for the same can).
-- cold: things the game keeps no place for at home. The mod keeps them, as rows of its own in the fridge.
-- packs: a pack of the fridge, and the bottle you take out of it.

local CHIPS, BAR, CAN, BOTTLE, BEER, APPLE, GLASS = 0xB8DE0169, 0x208050A0, 0x1B7B1428, 0xBF00AE66, 0x8F4C46D5, 0x02EF44A1, 0x285FAF60 -- the game's own gestures

export type Good = { name: string, home: number, n: number, dish: string? } -- dish: to eat, not for the fridge
export type Cold = { name: string, item: number, gesture: number, art: string }
local Goods = { of = {} :: { [number]: Good }, by_model = {} :: { [number]: number }, snacks = {} :: { any }, cold = {} :: { [number]: Cold },
    cold_of = {} :: { [number]: number }, packs = {} :: { [number]: number }, snack_homes = {} :: { number },
    names = {} :: { [number]: string }, kept = {} :: { [number]: { name: string, item: number, gesture: number } } } -- of what the game keeps at home; how to have one there and then

local HOME = {
    { "Sprunk", 0x3F9C09B6, 1, { 0x65136655, 0xAA9A3D95 } },
    { "Sprunk Light", 0x3F9C09B6, 1, { 0x2C19F463 } },
    { "Sprunk Fuel", 0xF1141769, 1, { 0x2A9057EE, 0x84E37E58 } },
    { "eCola", 0x74D97430, 1, { 0x547DC52A, 0x4990FB84 } },
    { "eCola Lite", 0x74D97430, 1, { 0xC56E5B95, 0xC93A2EE0 } },
    { "Rainé Water", 0x69BC5388, 1, { 0xB71C4296, 0x54A26FAD } },
    { "CBD Soda", 0x40E3C482, 1, { 0x27438502 } },
    { "Mr Enigma", 0x140FB29A, 1, { 0x37E10BF1, 0xB85AD916 } },
    { "Fizzazz", 0xAA685F49, 1, { 0x1A5650DC, 0x93F6104D } },
    { "Blitz Green", 0xB6332257, 1, { 0xF309C73B } },
    { "Blitz Berry", 0x24E8FFC5, 1, { 0x0547EBB7 } },
    { "Protein Shake", 0x559C7B9F, 1, { 0xE3993CA6 } },
    { "Patriot", 0x367DE062, 1, { 0x9A754A3D, 0xC9DABB95 } },
    { "Pindayho", 0x644970A6, 1, { 0x82C50F74 } },
    { "Logger", 0x1B00D542, 1, { 0xD123A7B0, 0x866B1ADE } },
    { "Lavazas", 0xA8B4C17A, 1, { 0x8019DF14, 0x9B086567 } },
    { "Barracho", 0x9A004546, 1, { 0x7936C965, 0x868BC293 } },
    { "Dreich", 0xA3E67035, 1, { 0xB71DFB36 } },
    { "Stronzo", 0xBD76596E, 1, { 0xD399E63C } },
    { "Pisswasser", 0xF6267653, 1, { 0xDBD9DB1F } },
    { "Phat Chips", 0xD1AF50E3, 1, { 0xD1AF50E3 } },
    { "Maize Balls", 0xF488EA4B, 1, { 0xF488EA4B } },
    { "Apple", 0x4406FED0, 1, { 0x4406FED0 } },
    { "Dignity Lager", 0x8E2245EF, 1, { 0x8E2245EF } },
    { "Steamboat", 0xD8F22377, 1, { 0xD8F22377 } },
    { "Pride Brew", 0xF27B3598, 1, { 0xF27B3598 } },
    { "Sub Sandwich", 0xB34B51F9, 1, { 0xBCC97AB7 } },
    { "Barracho 6-pack", 0x9A004546, 6, { 0x019ACBB9 } },
    { "Lavazas 6-pack", 0xA8B4C17A, 6, { 0x0FF86874 } },
    { "Pindayho 6-pack", 0x644970A6, 6, { 0xA20B0C97 } },
    { "Logger 6-pack", 0x1B00D542, 6, { 0xE7429709 } },
    { "Patriot 6-pack", 0x367DE062, 6, { 0x546CF15C } },
    { "Pisswasser 6-pack", 0xF6267653, 6, { 0x4A55DD2E } },
}
for _, r in HOME :: { any } do
    for _, id in r[4] do
        Goods.of[id] = { name = r[1], home = r[2], n = r[3] }
    end
end

-- What it is in the fridge, name, the item you drink or eat, gesture, picture (as in eatme_menus.luau)
for _, r in {
    { 0x40E3C482, "CBD Soda", 0x27438502, CAN, "can" },
    { 0x140FB29A, "Mr Enigma Soda", 0x37E10BF1, CAN, "can" },
    { 0xAA685F49, "Fizzazz Soda", 0x1A5650DC, CAN, "can" },
    { 0xB6332257, "Blitz Green Smoothie", 0xF309C73B, BOTTLE, "green" },
    { 0x24E8FFC5, "Blitz Berry Smoothie", 0x0547EBB7, BOTTLE, "shake" },
    { 0x559C7B9F, "Protein Shake", 0xE3993CA6, BOTTLE, "protein" }, -- the game keeps one, no more
    { 0xD1AF50E3, "Phat Chips", 0xD1AF50E3, CHIPS, "chips" },
    { 0xF488EA4B, "Maize Balls", 0xF488EA4B, CHIPS, "chips" },
    { 0x4406FED0, "Apple", 0x4406FED0, APPLE, "apple" },
    { 0x0DB663CA, "Coconut Water", 0x0DB663CA, GLASS, "juice" },
    { 0x8E2245EF, "Dignity Lager", 0x8E2245EF, BEER, "beer" },
    { 0xD8F22377, "Steamboat Beer", 0xD8F22377, BEER, "beer" },
    { 0xF27B3598, "Pride Brew", 0xF27B3598, BEER, "beer" },
} :: { any } do
    Goods.cold[r[1]] = { name = r[2], item = r[3], gesture = r[4], art = r[5] }
    Goods.cold_of[r[3]] = r[1]
end

Goods.packs = {
    [0xA97B9828] = 0xF6267653, -- Pisswasser
    [0x0C6E5DB4] = 0x367DE062, -- Patriot
    [0x1B91FBFB] = 0xA8B4C17A, -- Lavazas
    [0x5377EBC6] = 0x644970A6, -- Pindayho
    [0xAEF4A2D2] = 0x1B00D542, -- Logger
    [0xE7DB948F] = 0x9A004546, -- Barracho
}

-- Ready to eat, from the hot counter or the cake stand: with the food of the couriers. The dish is the app's own of that name.
for _, r in {
    { "Cheeseburger", 0xD14F014F, "D14F014F" },
    { "Glazed Donut", 0xEA94B33A, "66BBE465" },
    { "Empanada", 0x43DB61F5, "14EB6F31" },
    { "Jamaican Patty", 0xA48FAACF, "6D7F58CB" },
    { "Hot Dog", 0x58C85228, "C592A013" },
} :: { any } do
    Goods.of[r[2]] = { name = r[1], home = 0, n = 1, dish = r[3] }
end

-- Name, item, gesture, picture; then the same one as the game keeps it at home.
Goods.snacks = {
    { "Quads Chips", 0x703BDA1B, CHIPS, "chips", 0xE4679774 },
    { "Flaming O's Chips", 0x52E1F510, CHIPS, "chips", 0xC2AF49A0 },
    { "Bocadillos Chips", 0x30C97AC1, CHIPS, "chips", 0x590FF684 },
    { "Candybox Chocolate", 0x63D38F18, BAR, "bar", 0x016F1802 },
    { "Meteorite Bar", 0x6D98A2A2, BAR, "bar", 0x306775F6 },
    { "Fuel Tank Bar", 0x918F1678, BAR, "bar", 0x2BEDA44A },
    { "Throb Bar", 0xBF5AF20F, BAR, "bar", 0xFB46C2FD },
}
for _, r in Goods.snacks do
    Goods.of[r[2]] = { name = r[1], home = r[5], n = 1 }
    table.insert(Goods.snack_homes, r[5])
end
table.insert(Goods.snack_homes, 0xB34B51F9) -- the sandwich

for _, r in HOME :: { any } do
    if Goods.cold[r[2]] == nil and Goods.names[r[2]] == nil then
        Goods.names[r[2]] = r[1]
    end
end
for _, r in Goods.snacks do
    Goods.names[r[5]] = r[1]
    Goods.kept[r[5]] = { name = r[1], item = r[2], gesture = r[3] }
end
for _, home in { 0x367DE062, 0x1B00D542 } do -- Patriot and Logger, which no place of the app sells
    Goods.kept[home] = { name = Goods.names[home], item = home, gesture = BEER }
end

-- What stands on the shelf (the low half of its model), should the game not say which item it is.
Goods.by_model = {
    [0xF88E2382] = 0x65136655,
    [0x1A6FD6E5] = 0x547DC52A,
    [0xD58CCB42] = 0x2A9057EE,
    [0x1CE988F1] = 0xC56E5B95,
    [0x3A900ADA] = 0x2C19F463,
    [0x509382F0] = 0x019ACBB9,
    [0xF646B510] = 0x019ACBB9,
    [0x3040AA0A] = 0x0FF86874,
    [0xF5D6E21B] = 0x0FF86874,
    [0x4EBB2372] = 0xA20B0C97,
    [0xDC556A0C] = 0xA20B0C97,
    [0x0EA43A29] = 0xB71C4296,
    [0x697A9F41] = 0x27438502,
    [0x8323CCD8] = 0xE7429709,
    [0x856ED8F4] = 0xE7429709,
    [0x6D195BED] = 0x703BDA1B,
    [0x6B47C29C] = 0x52E1F510,
    [0x7DF1BBA2] = 0x37E10BF1,
    [0x16A9D619] = 0x1A5650DC,
    [0xBC478945] = 0x30C97AC1,
    [0xC7BC27D2] = 0x9A754A3D,
    [0x92D8F2B4] = 0x82C50F74,
    [0xB274B9D0] = 0xD123A7B0,
    [0xE62056CC] = 0xD123A7B0,
    [0x4FCE48AA] = 0x8019DF14,
    [0x931F8C1C] = 0x918F1678,
    [0x17EFE590] = 0xBF5AF20F,
    [0x59B9260A] = 0x63D38F18,
    [0x6B694783] = 0x6D98A2A2,
    [0xCFE68CD5] = 0x6D98A2A2,
    [0x68B478ED] = 0xF309C73B,
    [0xB841CA87] = 0x0547EBB7,
    [0xBF8CBB20] = 0xBCC97AB7,
}

return Goods
