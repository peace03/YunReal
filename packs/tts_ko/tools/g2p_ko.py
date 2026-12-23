"""Korean number reading and a small Hangul -> IPA pass for lipsync (own code, standard library only).

Only the mouth shape matters here, so the rules cover what moves the lips / jaw: syllable
decomposition, liaison (a coda moves into a following empty onset) and coda neutralisation.
Symbols are those of the engine's viseme table (engine/facial/src/viseme_tables.cpp).
"""
from __future__ import annotations

CHO = ["k", "k", "n", "t", "t", "ɾ", "m", "p", "p", "s", "s", "", "ʧ", "ʧ", "ʧ", "k", "t", "p", "h"]
JUNG = [["a"], ["ɛ"], ["j", "a"], ["j", "ɛ"], ["ʌ"], ["e"], ["j", "ʌ"], ["j", "e"], ["o"], ["w", "a"],
        ["w", "ɛ"], ["w", "e"], ["j", "o"], ["u"], ["w", "ʌ"], ["w", "e"], ["w", "i"], ["j", "u"], ["ə"],
        ["i"], ["i"]]
# coda index -> (symbol when it closes the syllable, symbol kept here on liaison, onset moved on)
JONG = [("", "", ""), ("k", "", "k"), ("k", "", "k"), ("k", "k", "s"), ("n", "", "n"), ("n", "n", "ʧ"),
        ("n", "", "n"), ("t", "", "t"), ("l", "", "ɾ"), ("k", "l", "k"), ("m", "l", "m"), ("l", "l", "p"),
        ("l", "l", "s"), ("l", "l", "t"), ("p", "l", "p"), ("l", "", "ɾ"), ("m", "", "m"), ("p", "", "p"),
        ("p", "p", "s"), ("t", "", "s"), ("t", "", "s"), ("ŋ", "ŋ", ""), ("t", "", "ʧ"), ("t", "", "ʧ"),
        ("k", "", "k"), ("t", "", "t"), ("p", "", "p"), ("t", "", "")]

DIGITS = "영일이삼사오육칠팔구"


def is_hangul(c):
    return "가" <= c <= "힣"


def _under_10000(n):
    out = ""
    for unit, name in ((1000, "천"), (100, "백"), (10, "십"), (1, "")):
        d, n = divmod(n, unit)
        if d:
            out += ("" if d == 1 and name else DIGITS[d]) + name
    return out


def sino_number(n):
    if n == 0:
        return DIGITS[0]
    out = ""
    for unit, name in ((10**12, "조"), (10**8, "억"), (10**4, "만"), (1, "")):
        d, n = divmod(n, unit)
        if d:
            out += ("" if d == 1 and name == "만" else _under_10000(d)) + name
    return out


def read_numbers(text):
    """Digits -> Sino-Korean reading (native counters such as 세 시 must be written out by the author)."""
    import re
    return re.sub(r"\d+", lambda m: sino_number(int(m.group())) if len(m.group()) <= 16 else m.group(), text)


def syllable_phonemes(word):
    """For each Hangul syllable of `word`: list of (symbol, relative weight)."""
    parts = []
    for c in word:
        i = ord(c) - 0xAC00
        parts.append([i // 588, (i % 588) // 28, i % 28])
    out, carried = [], ""
    for k, (cho, jung, jong) in enumerate(parts):
        phones = []
        onset = carried or CHO[cho]
        carried = ""
        if onset:
            phones.append((onset, 0.6))
        vowel = JUNG[jung]
        if len(vowel) == 2:
            phones.append((vowel[0], 0.4))
        phones.append((vowel[-1], 2.0))
        if jong:
            closed, kept, moved = JONG[jong]
            if k + 1 < len(parts) and parts[k + 1][0] == 11 and moved:  # next onset is ㅇ: liaison
                carried = moved
                if kept:
                    phones.append((kept, 0.5))
            else:
                phones.append((closed, 0.8))
        out.append(phones)
    return out
