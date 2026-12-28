// WSmacOS © 2026 Marek Wesołowski - wesmar
// The applications of macOS for WSmacOS.exe, run by osascript as the user who is logged in: one JSON document with
// the name, the identifier, the version, the place and the icon (PNG, Base64) of each. The icons take their time, so
// those that Windows has already are left out: the parameter is a list of "identifier version", a line each. With
// "names" as the second parameter all are left out.
ObjC.import('AppKit');
const files = $.NSFileManager.defaultManager;
const kIcon = 320, kDeepest = 3;
const kFolders = ['/Applications', $('~/Applications').stringByExpandingTildeInPath.js, '/System/Applications', '/System/Cryptexes/App/System/Applications'];

// A picture as PNG, or nothing when it is an empty frame. A full square gets the shape that macOS gives to icons.
function drawn(image) {
    if (image.isNil()) return undefined;
    const pixels = $.NSBitmapImageRep.alloc.initWithBitmapDataPlanesPixelsWidePixelsHighBitsPerSampleSamplesPerPixelHasAlphaIsPlanarColorSpaceNameBytesPerRowBitsPerPixel(
        null, kIcon, kIcon, 8, 4, true, false, $.NSDeviceRGBColorSpace, 0, 0);
    const solid = (x, y) => pixels.colorAtXY(x * kIcon, y * kIcon).alphaComponent > 0.05;
    $.NSGraphicsContext.saveGraphicsState;
    $.NSGraphicsContext.setCurrentContext($.NSGraphicsContext.graphicsContextWithBitmapImageRep(pixels));
    const all = $.NSMakeRect(0, 0, kIcon, kIcon);
    image.drawInRect(all);
    if (solid(0.01, 0.01) && solid(0.99, 0.99)) {
        const edge = kIcon * 100 / 1024, side = kIcon - 2 * edge, shape = $.NSMakeRect(edge, edge, side, side);
        $.NSColor.clearColor.set;
        $.NSRectFill(all);
        $.NSBezierPath.bezierPathWithRoundedRectXRadiusYRadius(shape, side * 0.225, side * 0.225).addClip;
        image.drawInRect(shape);
    }
    $.NSGraphicsContext.restoreGraphicsState;
    if (![0.5, 0.35, 0.65].some(x => [0.5, 0.35, 0.65].some(y => solid(x, y)))) return undefined;
    return pixels.representationUsingTypeProperties($.NSBitmapImageFileTypePNG, $({})).base64EncodedStringWithOptions(0).js;
}

// The file with the application's own picture first. IconServices, which NSWorkspace asks, draws the icons of a new
// macOS for minutes and gives empty frames until then. Without a picture the next list asks again.
function icon(bundle, path) {
    const name = bundle.objectForInfoDictionaryKey($('CFBundleIconFile'));
    const file = name.isNil() ? name : bundle.pathForResourceOfType(name.stringByDeletingPathExtension, $('icns'));
    return (file.isNil() ? undefined : drawn($.NSImage.alloc.initWithContentsOfFile(file))) || drawn($.NSWorkspace.sharedWorkspace.iconForFile($(path)));
}

const found = new Map();
let known, icons;

function look(folder, depth) {
    const names = files.contentsOfDirectoryAtPathError($(folder), null);
    if (names.isNil()) return;
    for (const name of ObjC.deepUnwrap(names)) {
        if (name.startsWith('.')) continue;
        const shown = folder + '/' + name, path = $(shown).stringByResolvingSymlinksInPath.js, isFolder = Ref();
        if (!files.fileExistsAtPathIsDirectory($(path), isFolder) || !isFolder[0]) continue;
        if (!name.endsWith('.app')) {
            if (depth < kDeepest) look(shown, depth + 1);
            continue;
        }
        const bundle = $.NSBundle.bundleWithPath($(path));
        if (bundle.isNil() || bundle.bundleIdentifier.isNil() || found.has(path)) continue;
        const id = bundle.bundleIdentifier.js, value = bundle.objectForInfoDictionaryKey($('CFBundleShortVersionString'));
        const version = value.isNil() ? '' : String(ObjC.unwrap(value));
        const app = {id: id, name: files.displayNameAtPath($(shown)).js.replace(/\.app$/, ''), version: version, path: path, apple: path.startsWith('/System/')};
        if (icons && !known.has(id + ' ' + version)) app.icon = icon(bundle, path);
        found.set(path, app);
    }
}

function run(parameters) {
    known = new Set(parameters[0].split('\n'));
    icons = parameters[1] !== 'names';
    for (const folder of kFolders) look(folder, 1);
    return JSON.stringify({apps: [...found.values()]});
}
