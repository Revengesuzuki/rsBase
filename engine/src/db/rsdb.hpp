// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once
// rsdb, the database core of rsBase. When rsengine receives the "rsdb" command in its UCI loop it switches to this
// mode and manages PGN databases over stdin/stdout with a line-based protocol: indexing, filtering, sorting, opening
// tree, position search, player and tournament index, duplicate games, saving. The protocol is documented at the top
// of rsdb.cpp.
#include <iosfwd>

namespace rs::db {

// Processes commands until "quit" arrives or the input ends.
void run(std::istream& in, std::ostream& out);

} // namespace rs::db
