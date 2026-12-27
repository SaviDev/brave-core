/* Copyright (c) 2026 The Brave Authors. All rights reserved.
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this file,
 * You can obtain one at https://mozilla.org/MPL/2.0/. */

package org.chromium.chrome.browser;

import org.chromium.build.annotations.NullMarked;

/** Single switch for Brave's own promotions: engagement notifications, callouts and prompts. */
@NullMarked
public final class BravePromos {
    private BravePromos() {}

    /** This fork never shows promotions. */
    public static boolean areEnabled() {
        return false;
    }
}
