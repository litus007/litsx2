#!/bin/bash

SCRIPTDIR=$(dirname "${BASH_SOURCE[0]}")

set -e

# While we use custom Qt builds for our releases, the Qt6 package will be good enough
# for just updating translations. Saves building it for this action alone.
# The runner images ship with an apt index that goes stale between refreshes, and a
# stale index turns the install into a 404 on a retired package revision.
sudo "$SCRIPTDIR/../../../../tools/retry.sh" apt-get update
"$SCRIPTDIR/../../../../tools/retry.sh" sudo apt-get -y install qt6-l10n-tools python3

"$SCRIPTDIR/../../../../tools/generate_fullscreen_ui_translation_strings.py"
"$SCRIPTDIR/../../../../tools/generate_update_fa_glyph_ranges.py"
PATH=/usr/lib/qt6/bin:$PATH "$SCRIPTDIR/../../../../litsx2-qt/Translations/update_base_translation.sh"
