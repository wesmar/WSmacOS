# WSmacOS © 2026 Marek Wesołowski - wesmar
# Puts the program that reads the notifications, which comes first through stdin, in its place and becomes it.
#   notices <bytes>
folder='/Library/Application Support/WSmacOS' program='/Library/Application Support/WSmacOS/Notices'
mkdir -p "$folder" && head -c "$1" > "$program.new" && chmod 755 "$program.new" || exit 1
if cmp -s "$program.new" "$program"; then rm "$program.new"; else mv -f "$program.new" "$program"; fi
exec "$program" notices
