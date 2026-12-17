// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "modules/project/wire.hpp"
#include "modules/core/module.hpp"

namespace slopigment::studio::slpj::detail {
// Only called on validated, bounded input. Both paths own every tile on return.
core::RasterSnapshot copy_mixed(const core::Document&);
void import_color(core::RasterSnapshot&, LayerId, project::wire::Bytes);
void restore_mixed(const project::wire::Index&, core::RasterSnapshot&);
}
