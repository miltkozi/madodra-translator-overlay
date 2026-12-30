"""Inlined into the pinned Fast server. Keep in sync with glossary.cpp."""


def _katakana(c):
    return (("ァ" <= c <= "ヿ" and c != "・") or "\u31f0" <= c <= "\u31ff"
            or "\uff66" <= c <= "\uff9f")


def _hiragana(c):
    return "ぁ" <= c <= "ゖ" or "ゝ" <= c <= "ゟ"


def _kana_boundary(text, pos, word):
    before = text[pos - 1] if pos else ""
    end = pos + len(word)
    after = text[end:end + 1]
    if _katakana(word[0]) and all(_katakana(c) or c == "・" for c in word):
        return not _katakana(before) and not _katakana(after)
    if len(word) > 3 or not all(map(_hiragana, word)):
        return True
    particles = "のはがをにともでへや"
    if _hiragana(before) and before not in particles and not text.endswith("から", 0, pos):
        return False
    if word == "うい" and before == "も":
        prior = text[pos - 2] if pos >= 2 else ""
        if (not ("\u3400" <= prior <= "\u9fff" or _hiragana(prior) or _katakana(prior))
                or after in ("や", "か")):
            return False
    if word == "さな":
        if before == "小" or text.startswith("がら", end):
            return False
        if ("\u3400" <= before <= "\u9fff" and not text.endswith("二葉", 0, pos)
                and after in ("の", "ん")):
            return False
    return (not _hiragana(after) or after in particles or after in "かだよね"
            or text.startswith(("ちゃん", "さん", "さま", "くん", "せんぱい", "って", "まで",
                                "なの", "なん", "なら", "じゃ"), end))
