// WSmacOS © 2026 Marek Wesołowski - wesmar
// Moves an application of macOS to the Trash, as the Finder does; run by osascript as the user who is logged in.
// "busy <name>" on the standard error: it is open.
ObjC.import('AppKit');

function fail(why) {
    $.NSFileHandle.fileHandleWithStandardError.writeData($(why + '\n').dataUsingEncoding($.NSUTF8StringEncoding));
    $.exit(1);
}

function run(parameters) {
    const path = parameters[0], why = Ref();
    for (const app of ObjC.unwrap($.NSWorkspace.sharedWorkspace.runningApplications))
        if (!app.bundleURL.isNil() && app.bundleURL.path.js === path) fail('busy ' + app.localizedName.js);
    if (!$.NSFileManager.defaultManager.trashItemAtURLResultingItemURLError($.NSURL.fileURLWithPath($(path)), null, why)) fail(why[0].localizedDescription.js);
}
