#import <AppKit/AppKit.h>

#include <QByteArray>
#include <QList>
#include <QUrl>

static NSString* const HostFilesMarker = @"org.moonlight-stream.host-files";

bool ClipboardHelperOwnsFilePasteboard(const QByteArray& token)
{
    if (token.isEmpty()) {
        return false;
    }
    @autoreleasepool {
        NSPasteboard* pb = [NSPasteboard generalPasteboard];
        const NSInteger count = pb.changeCount;
        NSString* marker = [pb.pasteboardItems.firstObject stringForType:HostFilesMarker];
        return [marker isEqualToString:[NSString stringWithUTF8String:token.constData()]] &&
               pb.changeCount == count;
    }
}

bool ClipboardHelperWriteFilePasteboard(const QList<QUrl>& urls, const QByteArray& token,
                                        int expectedChangeCount)
{
    @autoreleasepool {
        NSMutableArray<NSPasteboardItem*>* items = [NSMutableArray array];
        NSString* marker = [NSString stringWithUTF8String:token.constData()];
        for (const QUrl& url : urls) {
            NSPasteboardItem* item = [[NSPasteboardItem alloc] init];
#if !__has_feature(objc_arc)
            [item autorelease];
#endif
            NSString* fileUrl = [NSString stringWithUTF8String:url.toEncoded().constData()];
            if (![item setString:fileUrl forType:NSPasteboardTypeFileURL] ||
                ![item setString:marker forType:HostFilesMarker]) {
                return false;
            }
            [items addObject:item];
        }
        NSPasteboard* pb = [NSPasteboard generalPasteboard];
        // Minimize the window between verifying the old clipboard and writing.
        if (items.count == 0 || pb.changeCount != expectedChangeCount) {
            return false;
        }
        [pb clearContents];
        return [pb writeObjects:items];
    }
}

extern "C" void ClipboardHelperSetBackgroundActivationPolicy()
{
    // Defense in depth behind LSUIElement in the helper bundle's Info.plist:
    // setting the background policy before NSApplication is created — and
    // therefore before the LaunchServices/Dock check-in — keeps the process
    // out of the Dock even if the bundle metadata is ever bypassed. Setting
    // the policy only after QGuiApplication exists is too late: the Dock has
    // already created a tile by then. Creating sharedApplication here is safe:
    // Qt reuses the same NSApplication instance when QGuiApplication is built.
    if (NSApp == nil) {
        [NSApplication sharedApplication];
    }
    [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
}

extern "C" int ClipboardHelperPasteboardChangeCount()
{
    return static_cast<int>([[NSPasteboard generalPasteboard] changeCount]);
}

// True when the pasteboard was produced by a macOS Finder file copy. Finder
// stamps node-reference flavors that QMimeData never surfaces (Qt only maps
// the flavors it understands), so this must read the raw pasteboard types.
// Finder copies carry only the 512x512 file icon as image data, whereas
// document/chat-app image copies attach real bitmaps alongside their cache
// file references and must still sync.
extern "C" bool ClipboardHelperIsFinderPasteboard()
{
    NSPasteboard* pb = [NSPasteboard generalPasteboard];
    for (NSPasteboardType type in pb.types) {
        if ([type isEqualToString:@"com.apple.finder.noderef"] || [type isEqualToString:@"fndf"]) {
            return true;
        }
    }
    return false;
}

// Write text and image flavors in ONE pasteboard transaction. Qt's macOS
// backend drops the text flavor from a QMimeData that also carries an
// image, so compound clipboard writes must bypass it. Returns false when
// either payload is unusable; callers then fall back to single-flavor
// writes.
extern "C" bool ClipboardHelperWritePasteboardCompound(const char* utf8Text,
                                                       const unsigned char* pngBytes,
                                                       int pngLength)
{
    if (utf8Text == nullptr || pngBytes == nullptr || pngLength <= 0) {
        return false;
    }

    @autoreleasepool {
        NSString* text = [[NSString alloc] initWithBytes:utf8Text
                                                  length:strlen(utf8Text)
                                                encoding:NSUTF8StringEncoding];
        NSData* pngData = [NSData dataWithBytes:pngBytes length:static_cast<NSUInteger>(pngLength)];
        NSImage* image = [[NSImage alloc] initWithData:pngData];
        if (text.length == 0 || pngData.length == 0 || image == nil) {
            return false;
        }

        NSData* tiff = [image TIFFRepresentation];

        NSPasteboard* pb = [NSPasteboard generalPasteboard];
        NSMutableArray<NSPasteboardType>* types = [NSMutableArray array];
        [types addObject:NSPasteboardTypeString];
        [types addObject:NSPasteboardTypePNG];
        if (tiff != nil) {
            [types addObject:NSPasteboardTypeTIFF];
        }
        [pb declareTypes:types owner:nil];
        [pb setString:text forType:NSPasteboardTypeString];
        [pb setData:pngData forType:NSPasteboardTypePNG];
        if (tiff != nil) {
            [pb setData:tiff forType:NSPasteboardTypeTIFF];
        }
        return true;
    }
}
