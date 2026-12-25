// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once
// Reads a JSON text (RFC 8259). Small and strict: enough for the answers of GitHub's API.
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rs::Json {

struct Value {
    enum Kind { Null, Bool, Number, String, Array, Object } kind = Null;
    bool truth = false;
    double number = 0;
    std::string text;
    std::vector<Value> items;
    std::map<std::string, Value> fields;

    // The field of an object. A missing one is Null, so that lookups can be chained.
    const Value& operator[](const std::string& key) const;
};

// Nothing when the text is not JSON or has something after the value
std::optional<Value> parse(std::string_view text);

} // namespace rs::Json
