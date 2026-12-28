// WSmacOS © 2026 Marek Wesołowski - wesmar
// The clipboard of macOS for WSmacOS.exe, run by osascript as the user who is logged in. Reads questions
// and writes answers, a JSON document a line: {"have": n} asks for what is there if its number is not n,
// {"text": ..., "png": ..., "files": [...], "secret": ...} puts something there. Each answer has the number.
ObjC.import('AppKit');
const board = $.NSPasteboard.generalPasteboard, input = $.NSFileHandle.fileHandleWithStandardInput, output = $.NSFileHandle.fileHandleWithStandardOutput;
const kSecret = 'org.nspasteboard.ConcealedType', kPng = 'public.png', kTiff = 'public.tiff', kText = 'public.utf8-plain-text', kFile = 'public.file-url';
const kMostFiles = 5000;
const user = $.NSProcessInfo.processInfo.userName.js;
const kMostWork = 32e6;
let work = 0;

function has(type) { return board.types.containsObject($(type)); }

// Finder names a file by a number that only macOS knows.
function files() {
    const found = [], items = board.pasteboardItems;
    if (items.isNil()) return found;
    for (let i = 0; i < Number(items.count) && i < kMostFiles; i++) {
        const text = items.objectAtIndex(i).stringForType(kFile);
        const url = text.isNil() ? text : $.NSURL.URLWithString(text).filePathURL;
        if (!url.isNil()) found.push(url.path.js);
    }
    return found;
}

function read(answer) {
    const copied = files();
    if (copied.length) {  // their names as text and their icons are there as well
        answer.files = copied;
        return;
    }
    if (has(kText)) answer.text = board.stringForType(kText).js;
    let picture = has(kPng) ? board.dataForType(kPng) : null;
    if (!picture && has(kTiff)) {
        const image = $.NSBitmapImageRep.imageRepWithData(board.dataForType(kTiff));
        if (!image.isNil()) picture = image.representationUsingTypeProperties($.NSBitmapImageFileTypePNG, $({}));
    }
    if (picture && !picture.isNil()) answer.png = picture.base64EncodedStringWithOptions(0).js;
    if (has(kSecret)) answer.secret = true;
}

function write(question) {
    board.clearContents;
    if (question.files) return board.writeObjects($(question.files.map(path => $.NSURL.fileURLWithPath($(path)))));
    if (question.text !== undefined) board.setStringForType($(question.text), kText);
    if (question.png) board.setDataForType($.NSData.alloc.initWithBase64EncodedStringOptions($(question.png), 0), kPng);
    if (question.secret) board.setStringForType($(''), kSecret);
}

// What it held is only given back at its end, so it ends after a while and says so with its last answer.
questions: while (work < kMostWork) {
    const line = $.NSMutableData.data;
    do {
        const bytes = input.availableData;
        if (!Number(bytes.length)) break questions;
        line.appendData(bytes);
    } while ($.NSString.alloc.initWithDataEncoding(line.subdataWithRange($.NSMakeRange(line.length - 1, 1)), $.NSISOLatin1StringEncoding).js !== '\n');
    const owner = $.NSFileManager.defaultManager.attributesOfItemAtPathError('/dev/console', null).objectForKey('NSFileOwnerAccountName').js;
    if (owner !== user) break;  // another user is there now
    const question = JSON.parse($.NSString.alloc.initWithDataEncoding(line, $.NSUTF8StringEncoding).js), answer = {};
    if (question.have === undefined) write(question);
    else if (question.have !== Number(board.changeCount)) read(answer);
    answer.count = Number(board.changeCount);
    work += 1e5 + 4 * (Number(line.length) + JSON.stringify(answer).length);
    if (work >= kMostWork) answer.last = true;
    output.writeData($(JSON.stringify(answer) + '\n').dataUsingEncoding($.NSUTF8StringEncoding));
}
