// Item 215 (Phase E5): G2P text -> tokens -> phonemes (included by g2p.cpp, inside yr::audio_gen).
// Tokens: words ([A-Za-z'] runs; hyphens split), numbers (spell_number), the Kokoro punctuation set
// and the symbols % & + @. Words resolve right to left so "the" / "to" / "in" see the next word.

namespace g2p_detail {

struct Token {
    enum Kind { Word, Punct } kind = Word;
    std::string text;
    Phon ps;
    bool resolved = false;
};

[[nodiscard]] inline std::vector<Token> tokenize(std::string_view text) {
    std::vector<Token> out;
    std::string cur;
    const auto flush = [&] {
        if (!cur.empty()) out.push_back({Token::Word, cur});
        cur.clear();
    };
    const auto push_word = [&](std::string w) { out.push_back({Token::Word, std::move(w)}); };
    for (usize i = 0; i < text.size();) {
        const auto c = static_cast<unsigned char>(text[i]);
        // Multi-byte punctuation: ’ ‘ (apostrophes), “ ” (quotes), — (dash), … (ellipsis).
        if (c == 0xE2 && i + 2 < text.size() && static_cast<unsigned char>(text[i + 1]) == 0x80) {
            const auto c2 = static_cast<unsigned char>(text[i + 2]);
            if (c2 == 0x98 || c2 == 0x99) { cur += '\''; i += 3; continue; }
            if (c2 == 0x9C || c2 == 0x9D || c2 == 0x94 || c2 == 0xA6) {
                flush();
                out.push_back({Token::Punct, std::string(text.substr(i, 3))});
                i += 3;
                continue;
            }
        }
        if (c >= 0x80) { // other non-ASCII: kept in the word, which then cannot be found
            cur += static_cast<char>(c);
            ++i;
            continue;
        }
        if (std::isalpha(c) || (c == '\'' && !cur.empty())) {
            cur += static_cast<char>(c);
            ++i;
            continue;
        }
        if (std::isdigit(c)) {
            flush();
            usize j = i;
            while (j < text.size() && (std::isdigit(static_cast<unsigned char>(text[j])) ||
                                       ((text[j] == ',' || text[j] == '.') && j + 1 < text.size() &&
                                        std::isdigit(static_cast<unsigned char>(text[j + 1]))))) ++j;
            while (j < text.size() && std::isalpha(static_cast<unsigned char>(text[j]))) ++j;
            const std::string tok(text.substr(i, j - i));
            const std::string words = spell_number(tok);
            if (words.empty()) {
                push_word(tok); // reported as unknown
            } else {
                usize s = 0;
                while (s < words.size()) {
                    const usize e = words.find(' ', s);
                    push_word(words.substr(s, e == std::string::npos ? std::string::npos : e - s));
                    s = e == std::string::npos ? words.size() : e + 1;
                }
            }
            i = j;
            continue;
        }
        flush();
        if (std::string_view(";:,.!?\"()").find(static_cast<char>(c)) != std::string_view::npos) {
            // "..." -> ellipsis
            if (c == '.' && i + 2 < text.size() && text[i + 1] == '.' && text[i + 2] == '.') {
                out.push_back({Token::Punct, "\xE2\x80\xA6"});
                i += 3;
                continue;
            }
            out.push_back({Token::Punct, std::string(1, static_cast<char>(c))});
        } else if (c == '%') {
            push_word("percent");
        } else if (c == '&') {
            push_word("and");
        } else if (c == '+') {
            push_word("plus");
        } else if (c == '@') {
            push_word("at");
        }
        ++i;
    }
    flush();
    for (auto& t : out) { // trailing apostrophes of quoted words: 'hello' -> hello
        if (t.kind == Token::Word) {
            while (t.text.size() > 1 && t.text.front() == '\'') t.text.erase(0, 1);
            if (t.text.size() > 2 && t.text.back() == '\'' && !t.text.ends_with("s'")) t.text.pop_back();
        }
    }
    return out;
}

} // namespace g2p_detail

Result<G2pResult> EnglishG2p::convert(std::string_view text, const G2pOptions& options) const {
    using g2p_detail::Token;
    if (contains_hangul(text)) {
        return make_error(ErrorCode::UnsupportedFeature, "Korean text: Kokoro-82M has no Korean voice (English only).");
    }
    auto tokens = g2p_detail::tokenize(text);
    G2pResult res;
    std::optional<bool> future_vowel;
    bool next_lower = false;
    for (usize k = tokens.size(); k-- > 0;) {
        Token& t = tokens[k];
        if (t.kind == Token::Punct) {
            const bool quote = t.text == "\"" || t.text == "\xE2\x80\x9C" || t.text == "\xE2\x80\x9D";
            if (!quote) future_vowel.reset();
            next_lower = false;
            continue;
        }
        u32 rating = 0;
        auto ps = impl_->word(t.text, future_vowel, next_lower, &rating);
        if (!ps || ps->empty()) {
            res.unknown.push_back(t.text);
            if (options.spell_unknown) ps = impl_->nnp(t.text);
        }
        if (ps && !ps->empty()) {
            t.ps = *ps;
            t.resolved = true;
            if (rating == 4) ++res.gold;
            else if (rating == 3) ++res.silver;
            else ++res.derived;
            const auto first = std::ranges::find_if(t.ps, [](char32_t c) { return c != kPrimary && c != kSecondary; });
            future_vowel = first != t.ps.end() && has(kVowels, *first);
        }
        next_lower = !t.text.empty() && std::islower(static_cast<unsigned char>(t.text[0])) != 0;
    }
    if (!res.unknown.empty() && !options.spell_unknown) {
        std::ranges::reverse(res.unknown);
        std::string list;
        for (const auto& w : res.unknown) list += (list.empty() ? "" : ", ") + w;
        return make_error(ErrorCode::InvalidArgument,
                          "Words not in the misaki lexicon (no espeak-ng fallback; rephrase or set spell_unknown): " + list);
    }
    std::ranges::reverse(res.unknown);
    Phon out;
    for (const Token& t : tokens) {
        if (t.kind == Token::Punct) {
            const bool opening = t.text == "(" || t.text == "\xE2\x80\x9C";
            if (opening && !out.empty() && out.back() != U' ') out += U' ';
            out += from_utf8(t.text);
            continue;
        }
        if (!t.resolved) continue;
        res.words.push_back(t.text);
        if (!out.empty() && out.back() != U' ' && out.back() != U'(' && out.back() != U'\u201C') out += U' ';
        out += t.ps;
    }
    res.phonemes = to_utf8(out);
    return res;
}
