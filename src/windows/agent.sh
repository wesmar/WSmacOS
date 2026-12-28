# WSmacOS © 2026 Marek Wesołowski - wesmar
# Puts WindowAgent, which comes through stdin, in its place and starts it in the session of the person who is logged in.
#   windows <port>
# It moves windows for the person, which macOS allows only the programs on its list for Accessibility. It is put on that list
# once; a person who takes it off again in the settings of macOS is heard.
folder='/Library/Application Support/WSmacOS' list='/Library/Application Support/com.apple.TCC/TCC.db' label=pl.kvc.WSmacOS.WindowAgent
program=$folder/WindowAgent job=$folder/WindowAgent.plist person=$(stat -f %u /dev/console)
mkdir -p "$folder" && cat > "$program.new" && chmod 755 "$program.new" || exit 1
if cmp -s "$program.new" "$program"; then rm "$program.new"; else mv -f "$program.new" "$program"; fi
if [ -z "$(sqlite3 "$list" "select 1 from access where service='kTCCServiceAccessibility' and client='$program'")" ]; then
    sqlite3 "$list" "insert into access(service,client,client_type,auth_value,auth_reason,auth_version,indirect_object_identifier,flags) values('kTCCServiceAccessibility','$program',1,2,4,1,'UNUSED',0)" || exit 1
    killall tccd 2> /dev/null
fi
cat > "$job" << END
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>Label</key><string>$label</string>
<key>ProgramArguments</key><array><string>$program</string><string>$1</string></array>
<key>RunAtLoad</key><true/>
<key>ProcessType</key><string>Interactive</string>
</dict></plist>
END
launchctl bootout "gui/$person/$label" 2> /dev/null
for try in 1 2 3 4 5; do
    launchctl bootstrap "gui/$person" "$job" 2> /dev/null && break
    sleep 0.2  # the one before it is still on its way out
done
launchctl kickstart "gui/$person/$label" > /dev/null && exit 0  # right after a login RunAtLoad alone starts nothing
exit 1
