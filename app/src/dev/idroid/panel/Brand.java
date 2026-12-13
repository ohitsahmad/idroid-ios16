// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

/**
 * What the app is called, in one place. The label Android shows is res/values/strings.xml's
 * app_name; this is for the places the app says its own name in code. Both move together, and
 * the package id (AndroidManifest.xml, the sockets, the CI) is a separate decision: see the
 * note in the rename patch.
 */
final class Brand {
    static final String NAME = "iDroid";

    private Brand() {}
}
