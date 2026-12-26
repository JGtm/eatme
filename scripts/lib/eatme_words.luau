-- EatMe: the languages. The English words stay where they are used, and are the key: Words.t("Your bag") gives them in your language, or
-- in English when nobody translated them yet. So a new dish or a new line needs nothing here: it shows in English until it is translated.
--
-- To add a language: copy eatme_words_fr.luau, translate the right side of each line (UTF-8, accents are fine), add one line to
-- Words.languages below, and the new file to $Files in installer/install.ps1. {name}, {n}... are filled in later: keep them as they are,
-- in the order your language wants.

local B = require("eatme_base")

export type Language = { id: string, name: string, file: string? }
export type Values = { [string]: string | number }
type Forms = { string }
type Book = { plural: ((number) -> number)?, metric: boolean?, clock24: boolean?, comma: string?, words: { [string]: string | Forms } }

local Words = {}

-- id: the game's own code of the language. name: what the settings show, in that language.
Words.languages = {
    { id = "en", name = "English" },
    { id = "fr", name = "Français", file = "eatme_words_fr" },
} :: { Language }

local ENGLISH: Book = { words = {} }
local books: { [string]: Book } = { en = ENGLISH }
local wish, now = "auto", "en" -- what you asked for; what is shown
local book = ENGLISH
local wait = 0

-- The game answers with the hash of the code ("fr").
local BY_HASH: { [number]: string } = {}
for _, l in ipairs(Words.languages) do
    BY_HASH[vise.joaat(l.id)] = l.id
end

local function open(id: string): Book
    if books[id] == nil then
        books[id] = ENGLISH
        for _, l in ipairs(Words.languages) do
            if l.id == id and l.file ~= nil then
                local ok, b = pcall(require, l.file)
                if ok and type(b) == "table" and type(b.words) == "table" then
                    books[id] = b
                else
                    B.log("language %s: not read, English is used (%s)", id, tostring(b))
                end
            end
        end
    end
    return books[id]
end

local function of_the_game(): string?
    local h = B.game("language")
    return if type(h) == "number" then BY_HASH[h % 0x100000000] or "en" else nil
end

local function show(id: string)
    if id ~= now then
        now, book = id, open(id)
        B.log("language: %s", id)
    end
end

-- "auto" (the game's), or one of the languages.
function Words.use(id: string)
    wish, wait = id, 0
    if id ~= "auto" then
        show(id)
    end
end
function Words.tick(dt: number)
    wait -= dt
    if wish == "auto" and wait <= 0 then
        wait = 2
        show(of_the_game() or now)
    end
end
function Words.now(): string
    return now
end

local function fill(words: string, with: Values?): string
    if with == nil then
        return words
    end
    return (string.gsub(words, "{(%w+)}", function(key: string): string?
        local v = with[key]
        return if v ~= nil then tostring(v) else nil
    end))
end

function Words.t(english: string, with: Values?): string
    local w = book.words[english]
    return fill(if type(w) == "string" then w else english, with)
end

-- One or several. The translation, under the English for several, is a list of forms: "plural" of the language says which one.
function Words.count(n: number, one: string, many: string, with: Values?): string
    local forms = book.words[many]
    local w = if n == 1 then one else many
    if type(forms) == "table" then
        w = forms[if book.plural ~= nil then book.plural(n) else (if n == 1 then 1 else 2)] or forms[#forms] or w
    elseif type(forms) == "string" then
        w = forms
    end
    local all: Values = if with ~= nil then table.clone(with) else {}
    all.n = n
    return fill(w, all)
end

-- Marks words that are kept in a table, and go through Words.t when they are shown.
function Words.later(english: string): string
    return english
end

-- How many letters: "é" is one, not two.
function Words.long(words: string): number
    return #string.gsub(words, "[\128-\191]", "") -- VISE has no utf8 library
end

-- Not more than that many bytes, never through the middle of a letter: the plugin takes 100 for a line of the fridge.
function Words.cut(words: string, most: number): string
    if #words <= most then
        return words
    end
    local to = most
    while to > 0 and bit32.band(string.byte(words, to + 1), 0xC0) == 0x80 do
        to -= 1
    end
    return string.sub(words, 1, to)
end

function Words.distance(metres: number): string
    local s: string
    if book.metric then
        s = if metres < 950 then string.format("%d m", math.floor(metres / 10 + 0.5) * 10) else string.format("%.1f km", metres / 1000)
    else
        local m = metres / 1609.344
        s = if m < 0.2 then string.format("%d ft", math.floor(metres * 3.2808 / 10 + 0.5) * 10) else string.format("%.1f mi", m)
    end
    return if book.comma ~= nil then (string.gsub(s, "%.", book.comma)) else s
end
function Words.clock(hour: number, minute: number): string
    return string.format("%d:%02d", if book.clock24 then hour else (hour - 1) % 12 + 1, minute)
end

return Words
