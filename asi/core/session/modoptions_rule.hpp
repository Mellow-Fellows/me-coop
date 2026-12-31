// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <array>
#include <charconv>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace modoptions {

enum class Kind { Group, Personal };
struct Option {
    char const* key;
    int row;
    int standard;
    int choices;
    Kind kind;
};

constexpr std::array<Option, 2> kRules{{{"replies", 901, 0, 2, Kind::Group}, {"skips", 902, 0, 2, Kind::Group}}};
using Rules = std::array<int, kRules.size()>;
constexpr Rules Standard() {
    Rules rules{};
    for (size_t i = 0; i < rules.size(); ++i) rules[i] = kRules[i].standard;
    return rules;
}

class Lines {
public:
    void Read(std::string_view text) {
        lines_.clear();
        while (!text.empty()) {
            size_t const end = text.find('\n');
            std::string_view line = text.substr(0, end);
            text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
            if (line.ends_with('\r')) line.remove_suffix(1);
            lines_.emplace_back(line);
        }
    }
    std::string Text() const {
        std::string text;
        for (std::string const& line : lines_) text += line + "\r\n";
        return text;
    }

    std::optional<int> Value(std::string_view key) const {
        for (std::string const& line : lines_)
            if (IsKeys(line, key)) return Number(std::string_view(line).substr(key.size() + 1));
        return std::nullopt;
    }
    void SetValue(std::string_view key, int value) {
        std::string const now = std::string(key) + "=" + std::to_string(value);
        for (std::string& line : lines_)
            if (IsKeys(line, key)) return void(line = now);
        lines_.push_back(now);
    }

    Rules Career(std::string_view career) const {
        for (std::string const& line : lines_)
            if (auto const c = AsCareer(line); c && c->key == career) return c->rules;
        return Standard();
    }
    void SetCareer(std::string_view career, Rules const& rules) {
        std::erase_if(lines_, [&](std::string const& line) { auto const c = AsCareer(line); return c && c->key == career; });
        if (rules == Standard()) return;
        std::string line = "career";
        for (int const value : rules) line += " " + std::to_string(value);
        lines_.push_back(line + " " + std::string(career));
    }
    void ForgetCareers() {
        std::erase_if(lines_, [](std::string const& line) { return AsCareer(line).has_value(); });
    }

private:
    struct CareerLine {
        Rules rules;
        std::string_view key;
    };
    static bool IsKeys(std::string_view line, std::string_view key) { return line.size() > key.size() && line.starts_with(key) && line[key.size()] == '='; }
    static std::optional<int> Number(std::string_view text) {
        int value = 0;
        auto const [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
        return error == std::errc() && end == text.data() + text.size() ? std::optional(value) : std::nullopt;
    }
    static std::optional<CareerLine> AsCareer(std::string_view line) {
        constexpr std::string_view kStart = "career ";
        if (!line.starts_with(kStart)) return std::nullopt;
        line.remove_prefix(kStart.size());
        CareerLine career{};
        for (size_t i = 0; i < career.rules.size(); ++i) {
            size_t const end = line.find(' ');
            if (end == std::string_view::npos) return std::nullopt;
            std::optional<int> const value = Number(line.substr(0, end));
            if (!value || *value < 0 || *value >= kRules[i].choices) return std::nullopt;
            career.rules[i] = *value;
            line.remove_prefix(end + 1);
        }
        career.key = line;
        return career.key.empty() ? std::nullopt : std::optional(career);
    }

    std::vector<std::string> lines_;
};

enum class Place {
    None,
    Making,
    Career,
};

class List {
public:
    void Add(Option const& option) {
        if (!Find(option.key)) personal_.push_back(option);
    }
    Option const* Find(std::string_view key) const {
        for (Option const& o : kRules)
            if (key == o.key) return &o;
        for (Option const& o : personal_)
            if (key == o.key) return &o;
        return nullptr;
    }
    std::vector<Option> const& Personal() const { return personal_; }

    int Value(Option const& o) const {
        if (o.kind == Kind::Group) return RulesHere()[Index(o)];
        std::optional<int> const kept = lines.Value(o.key);
        return kept && Has(o, *kept) ? *kept : o.standard;
    }
    bool MayChange(Option const& o) const { return o.kind == Kind::Personal || here_.place != Place::None; }

    enum class Answer { Set, Same, NoCareer, NoSuchValue };
    Answer Set(Option const& o, int value) {
        if (!Has(o, value)) return Answer::NoSuchValue;
        if (!MayChange(o)) return Answer::NoCareer;
        if (Value(o) == value) return Answer::Same;
        if (o.kind == Kind::Personal) return lines.SetValue(o.key, value), Answer::Set;
        Rules rules = RulesHere();
        rules[Index(o)] = value;
        if (here_.place == Place::Making) here_.making = rules;
        else lines.SetCareer(here_.career, rules);
        return Answer::Set;
    }
    void ForgetCareers() { lines.ForgetCareers(), here_.making = Standard(), before_.making = Standard(); }

    void WorldComes(Place place, std::string_view career = {}) { here_ = {place, std::string(career), Standard()}; }
    void Leaves() { before_ = here_; }
    void Failed() { here_ = before_; }
    void Made(std::string_view career) {
        lines.SetCareer(career, here_.place == Place::Making ? here_.making : Standard());
        here_ = {Place::Career, std::string(career), Standard()};
    }

    Place Where() const { return here_.place; }
    std::string const& Career() const { return here_.career; }

    Lines lines;

private:
    static bool Has(Option const& o, int value) { return value >= 0 && value < o.choices; }
    static size_t Index(Option const& o) {
        size_t i = 0;
        while (i + 1 < kRules.size() && std::string_view(kRules[i].key) != o.key) ++i;
        return i;
    }
    Rules RulesHere() const {
        return here_.place == Place::Career ? lines.Career(here_.career) : here_.place == Place::Making ? here_.making : Standard();
    }

    struct Here {
        Place place = Place::None;
        std::string career;
        Rules making = Standard();
    } here_, before_;
    std::vector<Option> personal_;
};

}
