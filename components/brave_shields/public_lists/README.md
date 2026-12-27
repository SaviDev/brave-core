# Ad-block lists from public sources

Brave's component server only answers builds that have a Brave services key.
This fork is built without one, so on Android `AdBlockPublicListSource`
downloads the catalog and the filter lists from the public addresses that Brave
itself uses to build those components.

The scriptlets and redirect resources of uBlock Origin are not published in the
format the filter engine reads. `ublock_resources.json` has them converted, and
is part of the app. Update it from time to time:

    git clone --depth 1 https://github.com/brave/uBlock
    node generate_ublock_resources.mjs uBlock

Current file: uBlock commit `f0ffc21fcad0eb90054f9a3ddba65a5abc435914`.

## License

`ublock_resources.json` is derived from uBlock Origin, Copyright (C)
2014-present Raymond Hill, and is under the GNU General Public License v3, not
under the MPL. Source: https://github.com/gorhill/uBlock
