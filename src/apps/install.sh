# WSmacOS © 2026 Marek Wesołowski - wesmar
# Installs one file for WSmacOS.exe, as root in macOS: install.sh <name> <bytes>, the file itself on the standard
# input. A disk image or an archive with applications, or with an installer package in it; an installer package;
# anything else opens in macOS as by a double click, and the person goes on there. What it writes, a line each:
#   step <check|install>     what it does now
#   percent <n>              of an installer package
#   ask <who signed it>      macOS does not trust it: waits for "yes" on the standard input
#   done <path>              of an application that is installed; empty for a package
#   open <path>              it is up to the person now
# The reason of a failure stands on the standard error; "busy <name>": that application is open.
export PATH=/usr/bin:/bin:/usr/sbin:/sbin LC_ALL=en_US.UTF-8
name=$1 bytes=$2
user=$(stat -f %u /dev/console)
[ "$user" -ge 500 ] || user=$(dscl . -list /Users UniqueID | awk '$2 > 500 && $1 !~ /^_/ { print $2 }' | sort -n | head -1)  # the oldest account
home=$(eval echo "~$(id -un "$user")")
box=$(mktemp -d /private/var/tmp/WSmacOS.XXXXXX) || exit 1
mounted=
leave() {
    [ -n "$mounted" ] && hdiutil detach -quiet -force "$mounted"
    rm -rf "$box"
}
trap leave EXIT
fail() { echo "$*" >&2; exit 1; }

file=$box/$name
head -c "$bytes" > "$file"
[ "$(stat -f %z "$file")" = "$bytes" ] || fail "The file did not arrive as a whole."

# Asks the person about something that Gatekeeper does not let pass.
trusted() {  # <path> <install|execute>
    local said
    said=$(spctl --assess --type "$2" --ignore-cache -vv "$1" 2>&1) && return 0
    local who
    who=$(sed -n 's/^origin=//p' <<< "$said" | head -1)
    echo "ask $who"
    local answer
    IFS= read -r answer
    [ "$answer" = yes ]
}

# The person sees it as if it had been loaded in macOS.
give() {
    local to=$home/Downloads/$name n=1
    while [ -e "$to" ]; do n=$((n + 1)); to="$home/Downloads/${name%.*} $n.${name##*.}"; done
    mv "$file" "$to" && chown "$user" "$to" || fail "The file cannot be put into Downloads."
    [ "$(stat -f %u /dev/console)" -ge 500 ] || notifyutil -1 com.apple.system.loginwindow.desktopUp > /dev/null
    launchctl asuser "$user" sudo -Hu "#$user" open "$to" || fail "macOS cannot open this file."
    echo "open $to"
    exit 0
}

package() {
    echo "step check"
    trusted "$1" install || exit 9
    echo "step install"
    local why=
    while IFS= read -r line; do
        case $line in
        installer:%*) line=${line#installer:%}; echo "percent ${line%%.*}" ;;
        installer:*) why=${line#installer: } ;;
        code\ *) [ "$line" = "code 0" ] || fail "$why" ;;
        esac
    done < <(installer -verboseR -pkg "$1" -target / 2>&1; echo "code $?")
    echo "done "
}

application() {
    local at="/Applications/$(basename "$1")" old=
    echo "step check"
    trusted "$1" execute || exit 9
    echo "step install"
    if [ -e "$at" ]; then
        pgrep -qf "^$at/Contents/MacOS/" && fail "busy $(basename "$at" .app)"
        old="$box/old.app"
        mv "$at" "$old" || fail "The version that is there cannot be replaced."
    fi
    if ! ditto "$1" "$at"; then
        rm -rf "$at"
        [ -n "$old" ] && mv "$old" "$at"
        fail "The application cannot be copied."
    fi
    chown -R "$user:admin" "$at"
    xattr -dr com.apple.quarantine "$at" 2> /dev/null
    echo "done $at"
}

# What a disk image or an archive holds.
contents() {
    local apps=() packages=() item
    while IFS= read -r -d '' item; do
        case $item in
        *.[pP][kK][gG]|*.mpkg) packages+=("$item") ;;
        *[iI]nstall*.app|*[uU]pdate*.app) ;;  # it wants to be opened, not copied
        *) apps+=("$item") ;;
        esac
    done < <(find "$1" -maxdepth 3 \( -name '.*' -o -type l \) -prune -o \( -name '*.app' -o -iname '*.pkg' -o -name '*.mpkg' \) -print0 -prune)
    if [ ${#apps[@]} -gt 0 ]; then
        for item in "${apps[@]}"; do application "$item"; done
    elif [ ${#packages[@]} -eq 1 ]; then package "${packages[0]}"
    else return 1
    fi
}

lower=$(tr '[:upper:]' '[:lower:]' <<< "$name")
case $lower in
*.pkg|*.mpkg) package "$file" ;;
*.dmg|*.iso|*.cdr)
    # An image with a licence agreement shows it to the person.
    hdiutil imageinfo "$file" 2> /dev/null | grep -q 'Software License Agreement: true' && give
    mounted=$box/image
    mkdir "$mounted"
    if ! hdiutil attach -quiet -nobrowse -readonly -noautoopen -mountpoint "$mounted" "$file" < /dev/null; then mounted=; give; fi
    contents "$mounted" || { hdiutil detach -quiet -force "$mounted"; mounted=; give; } ;;
*.zip|*.tar|*.tgz|*.tbz|*.txz|*.tar.*|*.7z|*.rar)
    mkdir "$box/out"
    case $lower in
    *.zip) ditto -x -k "$file" "$box/out" 2> /dev/null || tar -xf "$file" -C "$box/out" 2> /dev/null || give ;;
    *) tar -xf "$file" -C "$box/out" 2> /dev/null || give ;;
    esac
    contents "$box/out" || give ;;
*) give ;;
esac
