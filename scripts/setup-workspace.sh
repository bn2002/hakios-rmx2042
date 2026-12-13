#!/bin/bash
# Prepare the source tree after a fresh clone. Nothing here touches the phone.
#
#   scripts/setup-workspace.sh
#
# Fetches Apple's xnu-8796.121.2 (the kernel of iOS 16.5) from apple-oss-distributions/xnu and puts
# the HakiOS kernel work on top of it, including the Realme 6i drivers:
#   third_party/hakios-lancelot/xnu/redwood.patch + xnu/files/  ->  third_party/hakios-lancelot/xnu-src/
# XNU itself is not in this repository (about 550 MB); this is the only thing downloaded here.
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
LANCELOT="$ROOT/third_party/hakios-lancelot"
XNU="$LANCELOT/xnu-src/xnu-8796.121.2"

mkdir -p "$ROOT/backup/partitions" "$ROOT/logs"

if [ -d "$XNU" ]; then
	echo "kernel tree already there: $XNU"
else
	"$LANCELOT/xnu/apply.sh"
fi

cat <<EOF

Done. Next steps are in docs/03-build.md:
  export THEOS=~/theos        # must contain sdks/iPhoneOS16.5.sdk
  cd third_party/hakios-lancelot && xnu-deps/setup.sh && ./xnu-build.sh -j8 -k
EOF
