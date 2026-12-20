#!/usr/bin/env bash
# Fetches the upstream sources and builds every native part of the app.
# Then build the APK in android/ with Gradle (see README).
set -euo pipefail
cd "$(dirname "$0")"
bash fetch-sources.sh
bash build-upstream.sh
bash build-native.sh
bash build-saves.sh
bash build-ftlman.sh
