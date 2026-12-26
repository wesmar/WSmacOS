# WSmacOS © 2026 Marek Wesołowski - wesmar
# Installs macOS from the inside. Apple's guest agent runs this as root at every start of the virtual
# machine during the installation: first in Recovery, then while the installer works, at last in the
# new macOS. WSmacOS puts the variables FILES DISK NAME FULLNAME PASSWORD LOGIN KEYBOARD LANGUAGE
# LOCALE ZONE LAYOUTS LAYOUT in front of it and reads the lines that begin with "@".
export PATH=/usr/bin:/bin:/usr/sbin:/sbin LANG=en_US.UTF-8
VOLUME="Macintosh HD"
fail() { echo "@failed $*"; exit 1; }
patient() { [ $SECONDS -lt 300 ] || fail "$*"; sleep 0.2; }

# Apple's Recovery: an empty disk, the installer on it, and off it goes.
prepare() {
	until [ -e "$FILES/InstallAssistant.pkg" ]; do patient "the folder with the installer is missing"; done
	local disk="" d
	for d in $(diskutil list | sed -n 's#^/dev/\(disk[0-9]*\) (.*physical.*#\1#p'); do
		diskutil info "$d" | grep -q "($DISK Bytes)" && disk=$d
	done
	[ -n "$disk" ] || fail "the disk for macOS is missing"
	diskutil list "$disk" | grep -q Apple_ && fail "there is something on the disk for macOS already"
	echo "@stage disk"
	diskutil eraseDisk APFS "$VOLUME" GPT "$disk" || fail "the disk could not be formatted"
	local app="/Volumes/$VOLUME/Install macOS.app"
	mkdir "$app" && tar xpf "$FILES/Application.tar" -C "$app" --strip-components 1 || fail "the installer could not be unpacked"
	# The installer reads the 18 GB of the package where they are.
	mkdir -p "$app/Contents/SharedSupport" && ln -s "$FILES/InstallAssistant.pkg" "$app/Contents/SharedSupport/SharedSupport.dmg"
	echo "@stage prepare"
	# Apple's installer writes the package to the disk and reads it back to check it, for minutes and without a word.
	# The disk counts both; no other one is written to.
	(while sleep 4 && kill -0 $$; do
		ioreg -r -c IOBlockStorageDriver -k Statistics -w 0 | sed -n 's/.*"Bytes (Read)"=\([0-9]*\).*"Bytes (Write)"=\([1-9][0-9]*\).*/\1 \2/p' |
			while read -r back there; do echo "@moved $((back + there))"; done
	done) 2> /dev/null &
	"$app/Contents/Resources/startosinstall" --agreetolicense --nointeraction --rebootdelay 1 --volume "/Volumes/$VOLUME" < /dev/null ||
		fail "Apple's installer ended with an error ($?)"
}

# Apple's installer at work, over more than one start: how long it still takes.
follow() {
	echo "@stage install"
	tail -n +1 -F /var/log/install.log | sed -l -n 's/.*Status is "About \([0-9]*\) minutes* remaining.*/@minutes \1/p; s/.*Status is "Less than.*/@minutes 0/p; s/.*Current phase name set to "\(.*\)"/phase \1/p'
}

# The keyboard layouts of Windows into these settings; without any macOS keeps its own.
layouts() {
	[ -n "$LAYOUTS" ] && defaults write "$1" AppleEnabledInputSources "$LAYOUTS" && defaults write "$1" AppleSelectedInputSources "$LAYOUT"
}

# The new macOS: its user, so that nothing asks at the first start, and what suits a virtual Mac.
finish() {
	echo "@stage finish"
	local home="/Users/$NAME" d k v b mac
	defaults write /Library/Preferences/.GlobalPreferences AppleLanguages -array "$LANGUAGE" $([ "$LANGUAGE" = en-US ] || echo en-US)
	defaults write /Library/Preferences/.GlobalPreferences AppleLocale "$LOCALE"
	[ -n "$ZONE" ] && systemsetup -settimezone "$ZONE" > /dev/null 2>&1
	# The shape of the keyboard, which macOS would ask about: product, vendor and country of Hyper-V's keyboard.
	defaults write /Library/Preferences/com.apple.keyboardtype keyboardtype -dict-add 65535-1452-0 -int "$KEYBOARD"
	# Its layouts: for the login window here, for the user below.
	layouts /Library/Preferences/com.apple.HIToolbox
	sysadminctl -addUser "$NAME" -fullName "$FULLNAME" -password "$PASSWORD" -home "$home" -admin
	id "$NAME" > /dev/null 2>&1 || fail "the user could not be added"
	v=$(createhomedir -c -u "$NAME" 2>&1)
	[ -d "$home/Library/Preferences" ] || fail "the user has no home folder: $v"
	# As root and by its path: the settings of a user who has never logged in are not served yet.
	d="$home/Library/Preferences/com.apple.HIToolbox"
	layouts "$d" && chown "$NAME:staff" "$d.plist" && chmod 600 "$d.plist"
	d="$home/Library/Preferences/com.apple.SetupAssistant"
	v=$(sw_vers -productVersion) b=$(sw_vers -buildVersion)
	for k in DidSeeAccessibility DidSeeActivationLock DidSeeAdditionalPrivacySettings DidSeeAppStore DidSeeAppearanceSetup DidSeeApplePaySetup DidSeeAvatarSetup \
		DidSeeCloudSetup DidSeeIntelligence DidSeeLockdownMode DidSeeOSShowcase DidSeePrivacy DidSeeScreenTime DidSeeSiriSetup DidSeeSyncSetup DidSeeSyncSetup2 \
		DidSeeTermsOfAddress DidSeeTouchIDSetup DidSeeTrueTone DidSeeTrueTonePrivacy DidSeeWallpaper DidSeeiCloudLoginForStorageServices SkipFirstLoginOptimization; do
		defaults write "$d" $k -bool true
	done
	for k in LastPreLoginTasksPerformedVersion LastSeenBuddyProductVersion LastSeenCloudProductVersion LastSeenDiagnosticsProductVersion LastSeenIntelligenceProductVersion \
		LastSeenSiriProductVersion LastSeenSyncProductVersion; do defaults write "$d" $k "$v"; done
	for k in LastPreLoginTasksPerformedBuild LastSeenBuddyBuildVersion; do defaults write "$d" $k "$b"; done
	chown "$NAME:staff" "$d.plist" && chmod 600 "$d.plist"
	# Settings that belong to this Mac alone, by its number.
	d="$home/Library/Preferences/ByHost"
	mac=$(ioreg -d2 -c IOPlatformExpertDevice | sed -n 's/.*"IOPlatformUUID" = "\(.*\)"/\1/p')
	# No sign of a missing Wi-Fi in the menu bar: this Mac has none, and its network works.
	mkdir -p "$d" && defaults write "$d/com.apple.controlcenter.$mac" WiFi -int 8
	# No screen saver: it plays a film in a window that nobody may see, and locks macOS behind the lock of Windows.
	defaults write "$d/com.apple.screensaver.$mac" idleTime -int 0
	chown -R "$NAME:staff" "$d" && chmod 700 "$d" && chmod 600 "$d"/*.plist
	# The automatic login; sysadminctl cannot turn it on before the first login.
	if [ -n "$LOGIN" ]; then
		defaults write /Library/Preferences/com.apple.loginwindow autoLoginUser "$NAME"
		(umask 077 && echo "$LOGIN" | base64 -d > /etc/kcpassword)
	fi
	# Windows decides when the screen and the computer sleep.
	pmset -a sleep 0 displaysleep 0 disksleep 0 > /dev/null
	touch /var/db/.AppleSetupDone
	rm -rf "/Applications/Install macOS.app" "/Install macOS.app"
	sync
	echo "@done $v $b"
	shutdown -h now
}

# Recovery and Apple's installer run from the same system. Only the installer names its disk image in the
# arguments of the kernel. The new macOS starts with that system too, while it still prepares its disks.
[ -d /System/Installation ] || { finish; exit; }
case "$(sysctl -n kern.bootargs)" in
*root-dmg=*) follow ;;
*-bsdmgroot*) ;;
*) prepare ;;
esac
