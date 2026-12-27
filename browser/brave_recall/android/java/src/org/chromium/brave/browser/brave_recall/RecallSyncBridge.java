/* Copyright (c) 2026 The Brave Authors. All rights reserved.
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this file,
 * You can obtain one at https://mozilla.org/MPL/2.0/. */

package org.chromium.brave.browser.brave_recall;

import android.content.Context;
import android.content.pm.PackageManager;
import android.content.pm.ProviderInfo;
import android.net.Uri;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;

import org.jni_zero.CalledByNative;
import org.jni_zero.JNINamespace;

import org.chromium.base.ContextUtils;
import org.chromium.base.Log;
import org.chromium.build.annotations.NullMarked;

import java.io.File;
import java.io.IOException;

/** Talks to the standalone Recall app, through a content provider that only answers this browser. */
@NullMarked
@JNINamespace("brave_recall")
final class RecallSyncBridge {
    private static final String TAG = "RecallSync";
    private static final String APP_PACKAGE = "com.bonsaiapp.recall";
    private static final String AUTHORITY = APP_PACKAGE + ".sync";

    /** SHA-256 of the certificates the app is signed with: development and release builds. */
    private static final String[] APP_CERTIFICATES = {
        "012583b191a422ac25aa62f12f2c54c006d6fcaf29413bb3364bf3b5966e86f1",
        "5455acd855b7b232577000d60a0db20905b361cc5dc5b8f8fbbdcc3b43097d1c",
    };

    private RecallSyncBridge() {}

    /**
     * Exchanges one batch of pages through {@code path}. Blocks. The result is {status, epoch, next,
     * more}; status is "ok", "disabled", "unavailable" or "error".
     */
    @CalledByNative
    private static String[] exchange(boolean push, String epoch, long after, String path) {
        Context context = ContextUtils.getApplicationContext();
        if (!isRecallInstalled(context.getPackageManager())) return failure("unavailable");
        int mode =
                push
                        ? ParcelFileDescriptor.MODE_READ_ONLY
                        : ParcelFileDescriptor.MODE_WRITE_ONLY
                                | ParcelFileDescriptor.MODE_CREATE
                                | ParcelFileDescriptor.MODE_TRUNCATE;
        try (ParcelFileDescriptor file = ParcelFileDescriptor.open(new File(path), mode)) {
            Bundle extras = new Bundle();
            extras.putParcelable("file", file);
            extras.putString("epoch", epoch);
            extras.putLong("after", after);
            Bundle reply =
                    context.getContentResolver()
                            .call(
                                    Uri.parse("content://" + AUTHORITY),
                                    push ? "push" : "pull",
                                    null,
                                    extras);
            if (reply == null) return failure("error");
            return new String[] {
                reply.getString("status", "error"),
                reply.getString("epoch", ""),
                Long.toString(reply.getLong("next")),
                Boolean.toString(reply.getBoolean("more")),
            };
        } catch (IOException | RuntimeException e) {
            // The app may be updating, or may not recognize this browser.
            Log.w(TAG, "Recall app not reachable", e);
            return failure("error");
        }
    }

    /** Any app could claim the authority while Recall is missing: check who is really there. */
    private static boolean isRecallInstalled(PackageManager packageManager) {
        ProviderInfo provider = packageManager.resolveContentProvider(AUTHORITY, 0);
        if (provider == null || !APP_PACKAGE.equals(provider.packageName)) return false;
        for (String certificate : APP_CERTIFICATES) {
            if (packageManager.hasSigningCertificate(
                    APP_PACKAGE, fromHex(certificate), PackageManager.CERT_INPUT_SHA256)) {
                return true;
            }
        }
        return false;
    }

    private static byte[] fromHex(String hex) {
        byte[] out = new byte[hex.length() / 2];
        for (int i = 0; i < out.length; i++) {
            out[i] = (byte) Integer.parseInt(hex.substring(i * 2, i * 2 + 2), 16);
        }
        return out;
    }

    private static String[] failure(String status) {
        return new String[] {status, "", "0", "false"};
    }
}
