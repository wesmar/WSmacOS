// WSmacOS © 2026 Marek Wesołowski - wesmar
// The notifications of macOS, for Windows: `WindowAgent notices`, started by root, reads for the person who is logged in what
// the Notification Center keeps, and says each change of it in a line of JSON:
//   {"new": id, "app": identifier, "title": …, "subtitle": …, "body": …}   {"gone": id}
// What was there at the start is old and is not said. The file system tells when to look; nothing asks again and again. It
// ends with its input, or when another person has logged in.
#import <Cocoa/Cocoa.h>
#include <fcntl.h>
#include <notify.h>
#include <pwd.h>
#include <sqlite3.h>
#include <sys/stat.h>

static NSString *gFolder;  // of the database
static sqlite3 *gBase;
static NSMutableSet *gKnown;
static dispatch_source_t gJournal;  // tells of what the Notification Center writes

static void Say(NSDictionary *news) {
    NSMutableData *line = [[NSJSONSerialization dataWithJSONObject:news options:0 error:nil] mutableCopy];
    [line appendBytes:"\n" length:1];
    if (write(STDOUT_FILENO, line.bytes, line.length) != (ssize_t)line.length) exit(0);
}

// A text, or a key for the texts of the application with what belongs into them.
static NSString *Text(id value, NSBundle *bundle) {
    if ([value isKindOfClass:NSString.class]) return value;
    if (![value isKindOfClass:NSArray.class] || ![[value firstObject] isKindOfClass:NSString.class]) return @"";
    NSMutableString *text = [([bundle localizedStringForKey:[value firstObject] value:nil table:nil] ?: [value firstObject]) mutableCopy];
    NSArray *inside = [value count] > 1 && [value[1] isKindOfClass:NSArray.class] ? value[1] : @[];
    for (NSUInteger i = 0; i < inside.count; ++i) {
        NSRange place = [text rangeOfString:[NSString stringWithFormat:@"%%%lu$@", (unsigned long)i + 1]];
        if (place.location == NSNotFound) place = [text rangeOfString:@"%@"];
        if (place.location != NSNotFound) [text replaceCharactersInRange:place withString:[inside[i] description]];
    }
    return text;
}

static NSBundle *Bundle(NSString *application) {
    static NSMutableDictionary *known;
    if (!known) known = [NSMutableDictionary dictionary];
    id bundle = known[application];
    if (!bundle) {
        NSURL *place = [NSWorkspace.sharedWorkspace URLForApplicationWithBundleIdentifier:application];
        known[application] = bundle = (place ? [NSBundle bundleWithURL:place] : nil) ?: NSNull.null;
    }
    return bundle == NSNull.null ? nil : bundle;
}

static void Look(BOOL say) {
    if (!gBase && sqlite3_open_v2([gFolder stringByAppendingPathComponent:@"db"].fileSystemRepresentation, &gBase, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) {
        sqlite3_close(gBase);
        gBase = NULL;
        return;
    }
    sqlite3_busy_timeout(gBase, 1000);
    sqlite3_stmt *question = NULL;
    if (sqlite3_prepare_v2(gBase, "select uuid, data from record order by rec_id", -1, &question, NULL) != SQLITE_OK) return;
    NSMutableSet *there = [NSMutableSet set];
    int answer;
    while ((answer = sqlite3_step(question)) == SQLITE_ROW) {
        const uint8_t *bytes = sqlite3_column_blob(question, 0);
        const int size = sqlite3_column_bytes(question, 0);
        NSMutableString *identity = [NSMutableString string];
        for (int i = 0; i < size; ++i) [identity appendFormat:@"%02x", bytes[i]];
        [there addObject:identity];
        if (!say || [gKnown containsObject:identity]) continue;
        NSData *data = [NSData dataWithBytes:sqlite3_column_blob(question, 1) length:sqlite3_column_bytes(question, 1)];
        NSDictionary *record = [NSPropertyListSerialization propertyListWithData:data options:0 format:NULL error:nil];
        if (![record isKindOfClass:NSDictionary.class] || ![record[@"app"] isKindOfClass:NSString.class] || ![record[@"req"] isKindOfClass:NSDictionary.class])
            continue;
        NSDictionary *request = record[@"req"];
        NSBundle *bundle = Bundle(record[@"app"]);
        Say(@{
            @"new": identity,
            @"app": record[@"app"],
            @"title": Text(request[@"titl"], bundle),
            @"subtitle": Text(request[@"subt"], bundle),
            @"body": Text(request[@"body"], bundle)
        });
    }
    sqlite3_finalize(question);
    if (answer != SQLITE_DONE) return;  // only a part of it was seen
    if (say)
        for (NSString *identity in gKnown)
            if (![there containsObject:identity]) Say(@{@"gone": identity});
    gKnown = there;
}

// The file system tells of a write a moment before the readers of the database can see it, and somebody else may hold it: so
// one more look follows a little later.
static void LookTwice(void) {
    static BOOL again;
    Look(YES);
    if (again) return;
    again = YES;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 200 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
        again = NO;
        Look(YES);
    });
}

static dispatch_source_t Follow(NSString *path, unsigned long mask, void (^changed)(unsigned long what)) {
    const int file = open(path.fileSystemRepresentation, O_EVTONLY | O_CLOEXEC);
    if (file < 0) return nil;
    dispatch_source_t source = dispatch_source_create(DISPATCH_SOURCE_TYPE_VNODE, file, mask, dispatch_get_main_queue());
    __weak dispatch_source_t weak = source;
    dispatch_source_set_event_handler(source, ^{
        dispatch_source_t strong = weak;
        if (strong) changed(dispatch_source_get_data(strong));
    });
    dispatch_source_set_cancel_handler(source, ^{ close(file); });
    dispatch_resume(source);
    return source;
}

static void FollowJournal(void) {
    if (gJournal) return;
    gJournal = Follow(
        [gFolder stringByAppendingPathComponent:@"db-wal"], DISPATCH_VNODE_WRITE | DISPATCH_VNODE_EXTEND | DISPATCH_VNODE_DELETE | DISPATCH_VNODE_RENAME,
        ^(unsigned long what) {
            if (what & (DISPATCH_VNODE_DELETE | DISPATCH_VNODE_RENAME)) {  // the Notification Center begins anew
                dispatch_source_cancel(gJournal);
                gJournal = nil;
                sqlite3_close(gBase);
                gBase = NULL;
                FollowJournal();
            }
            LookTwice();
        });
}

int Notices(void) {
    struct stat console;
    if (stat("/dev/console", &console)) return 1;
    const uid_t person = console.st_uid;
    const struct passwd *entry = getpwuid(person);
    if (!entry || person < 500) return 1;
    gFolder = [@(entry->pw_dir) stringByAppendingPathComponent:@"Library/Group Containers/group.com.apple.usernoted/db2"];
    // With the rights of the person, so that no file of the database ever belongs to root.
    if (setgid(entry->pw_gid) || setuid(person)) return 1;
    signal(SIGPIPE, SIG_IGN);

    gKnown = [NSMutableSet set];
    Look(NO);
    static dispatch_source_t folder;
    folder = Follow(gFolder, DISPATCH_VNODE_WRITE, ^(unsigned long what) {
        FollowJournal();
        LookTwice();
    });
    if (!folder) return 2;
    FollowJournal();
    Look(YES);

    static dispatch_source_t input;
    input = dispatch_source_create(DISPATCH_SOURCE_TYPE_READ, STDIN_FILENO, 0, dispatch_get_main_queue());
    dispatch_source_set_event_handler(input, ^{
        char bytes[256];
        if (read(STDIN_FILENO, bytes, sizeof bytes) <= 0) exit(0);
    });
    dispatch_resume(input);
    int token = 0;
    notify_register_dispatch("com.apple.system.loginwindow.desktopUp", &token, dispatch_get_main_queue(), ^(int which) {
        struct stat now;
        if (!stat("/dev/console", &now) && now.st_uid != person) exit(0);
    });
    dispatch_main();
}
