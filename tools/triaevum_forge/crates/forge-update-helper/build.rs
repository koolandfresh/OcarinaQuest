// Copyright TriAevum contributors
// SPDX-License-Identifier: GPL-3.0-or-later

include!("../../build_support/windows_icon.rs");

fn main() {
    embed_windows_icon("../../../triaevum_release/branding/windows/ocarinaquest.ico");
}
