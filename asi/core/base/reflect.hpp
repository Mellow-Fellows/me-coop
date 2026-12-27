// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <string>

#include "LESDK/Headers.hpp"

namespace mecoop {

UObject* FindObjectBySuffix(std::string const& suffix);
UObject* EngineFindObject(std::string const& path);
UObject* EngineFindObject(std::string const& path, UClass* cls);

UProperty* FindProperty(UObject* object, std::string const& name);

bool ResolvePath(UObject* root, std::string const& path, UObject** owner, UProperty** property, std::string* error);

std::string FormatValue(UObject* object, UProperty* property);
std::string FormatValueAt(BYTE* field, UProperty* property);

bool SetValue(UObject* object, UProperty* property, std::string const& text, std::string* error);

std::string PropertyKind(UProperty* property);

}
