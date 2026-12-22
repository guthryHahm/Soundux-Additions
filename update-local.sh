#!/usr/bin/env bash
set -euo pipefail

# Resolve relative paths from the repository, even when run from elsewhere.
cd -- "$(dirname -- "$0")"
build_dir=build/phase1
install_dir="${HOME:?}/.local/opt/soundux-plus"
applications_dir="${XDG_DATA_HOME:-$HOME/.local/share}/applications"
launcher="$applications_dir/io.github.Soundux.desktop"

for tool in git cmake pkg-config pgrep rsync; do
    if ! command -v "$tool" >/dev/null; then
        echo "Missing $tool. See the Linux build dependencies in README.md." >&2
        exit 1
    fi
done

check_stopped() {
    if pgrep -u "$EUID" -x soundux >/dev/null; then
        echo "Quit Soundux from the system tray before installing." >&2
        exit 1
    elif [[ $? != 1 ]]; then
        echo "Could not check for running Soundux processes." >&2
        exit 1
    fi
}

check_stopped
echo "Preparing dependencies and building Soundux+..."
git submodule update --init --recursive
cmake -S . -B "$build_dir" -DCMAKE_BUILD_TYPE=Release
cmake --build "$build_dir" --parallel "${JOBS:-3}"

# Never prune the installed frontend if the build output is incomplete.
if [[ ! -x "$build_dir/soundux" || ! -s "$build_dir/dist/index.html" || ! -s "$build_dir/soundux.png" ]]; then
    echo "Incomplete build. The existing installation was left alone." >&2
    exit 1
fi
check_stopped
if [[ -L "$install_dir" || -L "$install_dir/dist" || -L "$launcher" ]]; then
    echo "Refusing to overwrite a symlinked installation or launcher." >&2
    exit 1
fi

mkdir -p "$install_dir/dist" "$applications_dir"
rsync -a --delete-delay --exclude='.git' "$build_dir/dist/" "$install_dir/dist/"
install -m 755 "$build_dir/soundux" "$install_dir/soundux"
install -m 644 "$build_dir/soundux.png" "$install_dir/soundux.png"

# The same desktop ID gives this user's launcher precedence over Flatpak.
cat > "$install_dir/io.github.Soundux.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=Soundux+
GenericName=Soundboard
Comment=Soundux+ soundboard
Exec=/usr/bin/env GDK_BACKEND=x11,wayland "$install_dir/soundux"
TryExec=$install_dir/soundux
Icon=$install_dir/soundux.png
StartupWMClass=Soundux
Terminal=false
Categories=Audio;Music;Player;AudioVideo;
EOF
install -m 644 "$install_dir/io.github.Soundux.desktop" "$launcher"
echo "Installed Soundux+ in $install_dir. Open Soundux+ from your applications menu."
