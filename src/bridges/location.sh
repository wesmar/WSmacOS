# WSmacOS © 2026 Marek Wesołowski - wesmar
# The position of Windows for macOS, which finds its own from the Wi-Fi networks around it and has no Wi-Fi here.
# Its service for that, locationd, takes a position from its settings when it starts.
#   location <on|off>
# Writes "on" or "off": whether the person has switched on Location Services in macOS, at first and with each change. A line
# on stdin is a position: <latitude> <longitude> <accuracy in meters>, or "none", which takes it away again. So does the word off.
keys='Latitude Longitude Accuracy Type'

[ -x /usr/libexec/locationd ] && id _locationd > /dev/null 2>&1 || exit  # Recovery
settings() { sudo -u _locationd defaults -currentHost "$1" com.apple.locationd "${@:2}" 2> /dev/null; }
kept() { settings read "SimulatedLocation$1"; }
# Apple's maps, in every program, refuse to look for a position on a Mac without Wi-Fi. This setting of their own ends that.
maps() { defaults "$1" /Library/Preferences/.GlobalPreferences MapsIgnoreDisabledWifi "${@:2}" 2> /dev/null; }
# macOS would take its time zone from the position, too, and be wrong each time Windows is. It has that of Windows since its
# installation. As long as the person has not chosen it in macOS.
zone() {
    sudo -u _timed defaults read com.apple.timed TMAutomaticTimeZoneEnabled > /dev/null 2>&1 && return
    sudo -u _timed defaults write com.apple.timed TMAutomaticTimeZoneEnabled -bool false
    launchctl kickstart -k system/com.apple.timed > /dev/null 2>&1
}
again() { launchctl kickstart -k system/com.apple.locationd > /dev/null 2>&1; }
none() {
    [ -n "$(kept Latitude)" ] || return
    for key in $keys; do settings delete "SimulatedLocation$key"; done
    maps delete
    again
}
[ "$1" = on ] || { none; exit; }

tell() {
    local now=off
    [ "$(settings read LocationServicesEnabled)" != 1 ] || now=on
    [ "$now" = "$told" ] || echo "$now"
    told=$now
}
exec 3<&0  # a command in the background loses its stdin
notifyutil -w com.apple.locationd/Prefs | { tell; while read -r news; do tell; done; } &
while read -r latitude longitude accuracy <&3; do
    [ "$latitude" != none ] || { none; continue; }
    # At a start of macOS it often has this one already.
    [ "$latitude $longitude $accuracy" != "$(kept Latitude) $(kept Longitude) $(kept Accuracy)" ] || continue
    zone
    settings write SimulatedLocationLatitude -float "$latitude"
    settings write SimulatedLocationLongitude -float "$longitude"
    settings write SimulatedLocationAccuracy -float "$accuracy"
    settings write SimulatedLocationType -int 4  # from Wi-Fi
    maps write -bool true
    again
done
kill $(jobs -p) 2> /dev/null  # the first process of it
