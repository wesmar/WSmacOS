# WSmacOS © 2026 Marek Wesołowski - wesmar
# Copies what was copied in Finder to a folder of Windows, as the user who is logged in.
#   clipfiles <folder> <most KB, 0: all>, with the paths on its input, each ended by a zero byte
# Ends with 3 when it is more than that: then nothing was copied.
list=$(mktemp) || exit 1
trap 'rm -f "$list"' EXIT
cat > "$list"
if [ "$2" -gt 0 ]; then
    size=$(xargs -0 du -sk < "$list" 2> /dev/null | awk '{ all += $1 } END { print all + 0 }')
    [ "$size" -gt "$2" ] && exit 3
fi
mkdir -p "$1" || exit 1
xargs -0 -J % cp -RX % "$1/" < "$list" 2> /dev/null  # without what only macOS keeps about a file
