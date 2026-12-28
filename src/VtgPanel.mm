// VirtualTabGroups.macos — dockable panel: NSOutlineView over the FolderNode
// tree. Rewrite of upstream VirtualTabGroupsPanel.cs (WinForms TreeView with
// hand-rolled multi-select/insertion lines) on native AppKit: NSOutlineView
// gives multi-selection, drag reordering, inline rename and theming for free.

#import "VtgPanel.h"

#include <unordered_map>

using vtg::FileNode;
using vtg::FolderNode;
using vtg::Node;
using vtg::StateStore;

static NSString *const kVtgDragType = @"org.nextpadplusplus.vtg.node";

// ── Item wrapper ────────────────────────────────────────────────────────────
// NSOutlineView items must be ObjC objects with stable identity per reload
// cycle. The item tree is rebuilt wholesale on every refresh, exactly like
// upstream's BindRoot.

@interface VtgItem : NSObject
@property(nonatomic, assign) Node *node;  // owned by the model tree
@property(nonatomic, strong) NSMutableArray<VtgItem *> *kids;
@end
@implementation VtgItem
@end

@class VtgController;

// ── Outline subclass: context menu + Return/Delete keys ─────────────────────

@interface VtgOutlineView : NSOutlineView
@property(nonatomic, weak) VtgController *controller;
@end

// ── Controller ──────────────────────────────────────────────────────────────

@interface VtgController
    : NSObject <NSOutlineViewDataSource, NSOutlineViewDelegate, NSTextFieldDelegate>
@property(nonatomic, assign) FolderNode *root;
@property(nonatomic, assign) StateStore *store;
@property(nonatomic, strong) VtgOutlineView *outline;
@property(nonatomic, strong) NSScrollView *scroll;
@property(nonatomic, strong) NSView *container;
@property(nonatomic, strong) NSTextField *emptyLabel;
@property(nonatomic, strong) NSMutableArray<VtgItem *> *topItems;
@property(nonatomic, copy) NSString *selectedId;  // model id of the selection
- (void)rebuild;
- (NSMenu *)menuForItem:(VtgItem *)item;
- (void)openItem:(VtgItem *)item;
- (void)removeItemModel:(Node *)node;
- (void)beginRenameRow:(NSInteger)row;
@end

static VtgController *gController = nil;

@implementation VtgOutlineView

- (NSMenu *)menuForEvent:(NSEvent *)event {
    NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
    NSInteger row = [self rowAtPoint:p];
    if (row >= 0) {
        if (![self.selectedRowIndexes containsIndex:(NSUInteger)row])
            [self selectRowIndexes:[NSIndexSet indexSetWithIndex:(NSUInteger)row]
              byExtendingSelection:NO];
        return [self.controller menuForItem:[self itemAtRow:row]];
    }
    [self deselectAll:nil];
    return [self.controller menuForItem:nil];
}

- (void)keyDown:(NSEvent *)event {
    NSString *chars = event.charactersIgnoringModifiers;
    if (chars.length == 1) {
        unichar c = [chars characterAtIndex:0];
        NSInteger row = self.selectedRow;
        if ((c == NSCarriageReturnCharacter || c == NSEnterCharacter) && row >= 0) {
            VtgItem *item = [self itemAtRow:row];
            if (item.node && !item.node->isFolder()) {
                [self.controller openItem:item];
                return;
            }
        }
        if ((c == NSDeleteCharacter || c == NSDeleteFunctionKey) && row >= 0) {
            VtgItem *item = [self itemAtRow:row];
            if (item.node) {
                [self.controller removeItemModel:item.node];
                return;
            }
        }
    }
    [super keyDown:event];
}

@end

@implementation VtgController {
    std::unordered_map<Node *, VtgItem *> _itemForNode;  // valid per rebuild
    BOOL _suppressPersist;  // during programmatic expand restore
}

- (instancetype)initWithRoot:(FolderNode *)root store:(StateStore *)store {
    if ((self = [super init])) {
        _root = root;
        _store = store;
        _topItems = [NSMutableArray array];
        _selectedId = @(store->lastSelectedId().c_str());
    }
    return self;
}

// ── View construction ───────────────────────────────────────────────────────

- (NSView *)makeView {
    self.container = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 280, 480)];

    VtgOutlineView *outline = [[VtgOutlineView alloc] initWithFrame:NSZeroRect];
    outline.controller = self;
    outline.identifier = @"VtgOutline";
    outline.headerView = nil;
    outline.allowsMultipleSelection = YES;
    outline.focusRingType = NSFocusRingTypeNone;
    outline.rowSizeStyle = NSTableViewRowSizeStyleSmall;
    outline.autoresizesOutlineColumn = YES;

    NSTableColumn *col = [[NSTableColumn alloc] initWithIdentifier:@"name"];
    col.resizingMask = NSTableColumnAutoresizingMask;
    [outline addTableColumn:col];
    outline.outlineTableColumn = col;

    outline.dataSource = self;
    outline.delegate = self;
    outline.target = self;
    outline.doubleAction = @selector(onDoubleClick:);
    [outline registerForDraggedTypes:@[ kVtgDragType ]];
    self.outline = outline;

    NSScrollView *scroll = [[NSScrollView alloc] initWithFrame:self.container.bounds];
    scroll.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    scroll.hasVerticalScroller = YES;
    scroll.drawsBackground = NO;
    scroll.documentView = outline;
    self.scroll = scroll;
    [self.container addSubview:scroll];

    NSTextField *empty = [NSTextField labelWithString:@"Right-click here to add open files"];
    empty.textColor = [NSColor secondaryLabelColor];
    empty.alignment = NSTextAlignmentCenter;
    empty.translatesAutoresizingMaskIntoConstraints = NO;
    [self.container addSubview:empty];
    [NSLayoutConstraint activateConstraints:@[
        [empty.centerXAnchor constraintEqualToAnchor:self.container.centerXAnchor],
        [empty.centerYAnchor constraintEqualToAnchor:self.container.centerYAnchor],
        [empty.leadingAnchor
            constraintGreaterThanOrEqualToAnchor:self.container.leadingAnchor
                                        constant:8],
    ]];
    self.emptyLabel = empty;

    [self rebuild];
    return self.container;
}

// ── Item tree (upstream BindRoot / RefreshFromModel) ────────────────────────

- (VtgItem *)buildItem:(Node *)node {
    VtgItem *item = [VtgItem new];
    item.node = node;
    item.kids = [NSMutableArray array];
    _itemForNode[node] = item;
    if (auto *folder = dynamic_cast<FolderNode *>(node)) {
        for (auto &child : folder->children)
            [item.kids addObject:[self buildItem:child.get()]];
    }
    return item;
}

- (void)rebuild {
    _itemForNode.clear();
    [self.topItems removeAllObjects];
    for (auto &child : _root->children)
        [self.topItems addObject:[self buildItem:child.get()]];

    _suppressPersist = YES;
    [self.outline reloadData];
    // Restore expanded state depth-first (parents before children).
    for (auto &pair : _itemForNode) {
        auto *folder = dynamic_cast<FolderNode *>(pair.first);
        if (folder && folder->expanded) [self.outline expandItem:pair.second];
    }
    _suppressPersist = NO;

    // Restore selection by model id.
    if (self.selectedId.length) {
        std::string want = self.selectedId.UTF8String;
        for (auto &pair : _itemForNode) {
            if (pair.first->id == want) {
                NSInteger row = [self.outline rowForItem:pair.second];
                if (row >= 0) {
                    _suppressPersist = YES;
                    [self.outline
                            selectRowIndexes:[NSIndexSet indexSetWithIndex:(NSUInteger)row]
                        byExtendingSelection:NO];
                    _suppressPersist = NO;
                }
                break;
            }
        }
    }

    self.emptyLabel.hidden = _root->children.size() > 0;
}

- (void)markDirty {
    if (_store && _root)
        _store->markDirty(*_root, self.selectedId.length ? self.selectedId.UTF8String : "");
}

// ── Data source ─────────────────────────────────────────────────────────────

- (NSInteger)outlineView:(NSOutlineView *)ov numberOfChildrenOfItem:(id)item {
    if (!item) return (NSInteger)self.topItems.count;
    return (NSInteger)((VtgItem *)item).kids.count;
}

- (id)outlineView:(NSOutlineView *)ov child:(NSInteger)index ofItem:(id)item {
    NSArray *kids = item ? ((VtgItem *)item).kids : self.topItems;
    return kids[(NSUInteger)index];
}

- (BOOL)outlineView:(NSOutlineView *)ov isItemExpandable:(id)item {
    return ((VtgItem *)item).node->isFolder();
}

// ── Delegate: cells ─────────────────────────────────────────────────────────

- (NSView *)outlineView:(NSOutlineView *)ov
     viewForTableColumn:(NSTableColumn *)col
                   item:(id)rawItem {
    VtgItem *item = rawItem;
    NSTableCellView *cell = [ov makeViewWithIdentifier:@"vtgCell" owner:self];
    if (!cell) {
        cell = [[NSTableCellView alloc] initWithFrame:NSMakeRect(0, 0, 200, 17)];
        cell.identifier = @"vtgCell";

        NSImageView *icon = [[NSImageView alloc] initWithFrame:NSZeroRect];
        icon.translatesAutoresizingMaskIntoConstraints = NO;
        [cell addSubview:icon];
        cell.imageView = icon;

        NSTextField *text = [[NSTextField alloc] initWithFrame:NSZeroRect];
        text.translatesAutoresizingMaskIntoConstraints = NO;
        text.bordered = NO;
        text.drawsBackground = NO;
        text.editable = YES;
        text.usesSingleLineMode = YES;
        text.lineBreakMode = NSLineBreakByTruncatingMiddle;
        text.font = [NSFont systemFontOfSize:[NSFont smallSystemFontSize]];
        text.delegate = self;
        [cell addSubview:text];
        cell.textField = text;

        [NSLayoutConstraint activateConstraints:@[
            [icon.leadingAnchor constraintEqualToAnchor:cell.leadingAnchor constant:2],
            [icon.centerYAnchor constraintEqualToAnchor:cell.centerYAnchor],
            [icon.widthAnchor constraintEqualToConstant:16],
            [icon.heightAnchor constraintEqualToConstant:16],
            [text.leadingAnchor constraintEqualToAnchor:icon.trailingAnchor constant:4],
            [text.trailingAnchor constraintEqualToAnchor:cell.trailingAnchor constant:-2],
            [text.centerYAnchor constraintEqualToAnchor:cell.centerYAnchor],
        ]];
    }

    Node *node = item.node;
    cell.textField.stringValue = @(node->name.c_str());
    cell.toolTip = nil;

    if (node->isFolder()) {
        cell.imageView.image = [NSImage imageNamed:NSImageNameFolder];
    } else {
        auto *file = static_cast<FileNode *>(node);
        NSString *path = @(file->path.c_str());
        NSImage *img = nil;
        if (vtg::isPathRooted(file->path) &&
            [[NSFileManager defaultManager] fileExistsAtPath:path]) {
            img = [[NSWorkspace sharedWorkspace] iconForFile:path];
        } else {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
            img = [[NSWorkspace sharedWorkspace]
                iconForFileType:path.pathExtension.length ? path.pathExtension : @"txt"];
#pragma clang diagnostic pop
        }
        cell.imageView.image = img;
        cell.toolTip = path;  // upstream tooltip = full path
    }
    return cell;
}

// ── Delegate: expand/collapse/selection persistence ─────────────────────────

- (void)outlineViewItemDidExpand:(NSNotification *)note {
    if (_suppressPersist) return;
    VtgItem *item = note.userInfo[@"NSObject"];
    if (auto *folder = dynamic_cast<FolderNode *>(item.node)) {
        folder->expanded = true;
        [self markDirty];
    }
}

- (void)outlineViewItemDidCollapse:(NSNotification *)note {
    if (_suppressPersist) return;
    VtgItem *item = note.userInfo[@"NSObject"];
    if (auto *folder = dynamic_cast<FolderNode *>(item.node)) {
        folder->expanded = false;
        [self markDirty];
    }
}

- (void)outlineViewSelectionDidChange:(NSNotification *)note {
    if (_suppressPersist) return;
    NSInteger row = self.outline.selectedRow;
    if (row < 0) return;
    VtgItem *item = [self.outline itemAtRow:row];
    if (item.node) {
        self.selectedId = @(item.node->id.c_str());
        [self markDirty];
    }
}

// ── Rename (inline edit) ────────────────────────────────────────────────────

- (void)controlTextDidEndEditing:(NSNotification *)note {
    NSTextField *field = note.object;
    NSInteger row = [self.outline rowForView:field];
    if (row < 0) return;
    VtgItem *item = [self.outline itemAtRow:row];
    if (!item.node) return;

    NSString *trimmed = [field.stringValue
        stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
    if (trimmed.length == 0) {  // upstream: cancel empty/whitespace edits
        field.stringValue = @(item.node->name.c_str());
        return;
    }
    if (item.node->name != trimmed.UTF8String) {
        item.node->name = trimmed.UTF8String;
        [self markDirty];
    }
}

- (void)beginRenameRow:(NSInteger)row {
    if (row < 0) return;
    NSTableCellView *cell = [self.outline viewAtColumn:0 row:row makeIfNecessary:YES];
    [self.outline.window makeFirstResponder:cell.textField];
}

// ── Open / double-click ─────────────────────────────────────────────────────

- (void)openItem:(VtgItem *)item {
    if (!item.node || item.node->isFolder()) return;
    vtgHostOpenEntry(static_cast<FileNode *>(item.node)->path);
}

- (void)onDoubleClick:(id)sender {
    NSInteger row = self.outline.clickedRow;
    if (row < 0) row = self.outline.selectedRow;
    if (row < 0) return;
    [self openItem:[self.outline itemAtRow:row]];
}

// ── Context menu (upstream Menu_Opening) ────────────────────────────────────

- (NSMenu *)menuForItem:(VtgItem *)item {
    NSMenu *menu = [[NSMenu alloc] initWithTitle:@""];
    Node *node = item ? item.node : nullptr;

    if (node && !node->isFolder()) {
        auto *file = static_cast<FileNode *>(node);
        BOOL onDisk = vtg::isPathRooted(file->path);

        NSMenuItem *open = [menu addItemWithTitle:@"Open"
                                           action:@selector(ctxOpen:)
                                    keyEquivalent:@""];
        open.target = self;
        open.representedObject = item;

        [menu addItem:[NSMenuItem separatorItem]];

        NSMenuItem *reveal = [menu addItemWithTitle:@"Reveal in Finder"
                                             action:onDisk ? @selector(ctxReveal:) : nil
                                      keyEquivalent:@""];
        reveal.target = onDisk ? self : nil;
        reveal.representedObject = item;

        NSMenuItem *copyPath = [menu addItemWithTitle:@"Copy full path"
                                               action:onDisk ? @selector(ctxCopyPath:) : nil
                                        keyEquivalent:@""];
        copyPath.target = onDisk ? self : nil;
        copyPath.representedObject = item;

        [menu addItem:[NSMenuItem separatorItem]];
        NSMenuItem *rename = [menu addItemWithTitle:@"Rename"
                                             action:@selector(ctxRename:)
                                      keyEquivalent:@""];
        rename.target = self;
        rename.representedObject = item;
        NSMenuItem *remove = [menu addItemWithTitle:@"Remove…"
                                             action:@selector(ctxRemove:)
                                      keyEquivalent:@""];
        remove.target = self;
        remove.representedObject = item;
        return menu;
    }

    // Folder or background.
    NSMenuItem *addActive = [menu addItemWithTitle:@"Add Active File"
                                            action:@selector(ctxAddActive:)
                                     keyEquivalent:@""];
    addActive.target = self;
    addActive.representedObject = item;
    NSMenuItem *addAll = [menu addItemWithTitle:@"Add All Open Files"
                                         action:@selector(ctxAddAllOpen:)
                                  keyEquivalent:@""];
    addAll.target = self;
    addAll.representedObject = item;
    NSMenuItem *newFolder = [menu addItemWithTitle:@"New Folder"
                                            action:@selector(ctxNewFolder:)
                                     keyEquivalent:@""];
    newFolder.target = self;
    newFolder.representedObject = item;

    if (node && node->isFolder()) {
        [menu addItem:[NSMenuItem separatorItem]];
        NSMenuItem *rename = [menu addItemWithTitle:@"Rename"
                                             action:@selector(ctxRename:)
                                      keyEquivalent:@""];
        rename.target = self;
        rename.representedObject = item;
        NSMenuItem *remove = [menu addItemWithTitle:@"Remove…"
                                             action:@selector(ctxRemove:)
                                      keyEquivalent:@""];
        remove.target = self;
        remove.representedObject = item;
        [menu addItem:[NSMenuItem separatorItem]];
        NSMenuItem *expand = [menu addItemWithTitle:@"Expand All"
                                             action:@selector(ctxExpandAll:)
                                      keyEquivalent:@""];
        expand.target = self;
        expand.representedObject = item;
        NSMenuItem *collapse = [menu addItemWithTitle:@"Collapse All"
                                               action:@selector(ctxCollapseAll:)
                                        keyEquivalent:@""];
        collapse.target = self;
        collapse.representedObject = item;
    }
    return menu;
}

- (FolderNode *)targetFolderForMenuItem:(NSMenuItem *)sender {
    VtgItem *item = sender.representedObject;
    if (item && item.node && item.node->isFolder())
        return static_cast<FolderNode *>(item.node);
    return _root;
}

- (void)ctxOpen:(NSMenuItem *)sender {
    [self openItem:sender.representedObject];
}

- (void)ctxReveal:(NSMenuItem *)sender {
    VtgItem *item = sender.representedObject;
    auto *file = dynamic_cast<FileNode *>(item.node);
    if (!file || !vtg::isPathRooted(file->path)) return;
    [[NSWorkspace sharedWorkspace]
        activateFileViewerSelectingURLs:@[ [NSURL fileURLWithPath:@(file->path.c_str())] ]];
}

- (void)ctxCopyPath:(NSMenuItem *)sender {
    VtgItem *item = sender.representedObject;
    auto *file = dynamic_cast<FileNode *>(item.node);
    if (!file || !vtg::isPathRooted(file->path)) return;
    NSPasteboard *pb = [NSPasteboard generalPasteboard];
    [pb clearContents];
    [pb setString:@(file->path.c_str()) forType:NSPasteboardTypeString];
}

- (void)ctxRename:(NSMenuItem *)sender {
    VtgItem *item = sender.representedObject;
    [self beginRenameRow:[self.outline rowForItem:item]];
}

- (void)ctxRemove:(NSMenuItem *)sender {
    VtgItem *item = sender.representedObject;
    if (item.node) [self removeItemModel:item.node];
}

- (void)ctxAddActive:(NSMenuItem *)sender {
    FolderNode *target = [self targetFolderForMenuItem:sender];
    std::string path = vtgHostCurrentEntryPath();
    if (path.empty()) return;
    if (vtg::addFile(*target, path)) {
        [self rebuild];
        [self markDirty];
    }
}

- (void)ctxAddAllOpen:(NSMenuItem *)sender {
    FolderNode *target = [self targetFolderForMenuItem:sender];
    bool any = false;
    for (const std::string &path : vtgHostAllOpenEntryPaths())
        if (!path.empty() && vtg::addFile(*target, path)) any = true;
    if (any) {
        [self rebuild];
        [self markDirty];
    }
}

- (void)ctxNewFolder:(NSMenuItem *)sender {
    FolderNode *target = [self targetFolderForMenuItem:sender];
    auto folder = std::make_unique<FolderNode>("New Folder");
    FolderNode *raw = folder.get();
    target->expanded = true;
    target->children.push_back(std::move(folder));
    self.selectedId = @(raw->id.c_str());
    [self rebuild];
    [self markDirty];
    // Begin inline rename of the fresh folder (upstream BeginEdit).
    auto found = _itemForNode.find(raw);
    if (found != _itemForNode.end())
        [self beginRenameRow:[self.outline rowForItem:found->second]];
}

- (void)expandAllUnder:(VtgItem *)item expand:(BOOL)expand {
    auto *folder = dynamic_cast<FolderNode *>(item.node);
    if (folder) folder->expanded = expand;
    if (expand) [self.outline expandItem:item expandChildren:YES];
    else [self.outline collapseItem:item collapseChildren:YES];
    // Mirror the recursive model flag update (outline notifications are
    // suppressed for collapsed descendants).
    for (VtgItem *kid in item.kids)
        if (kid.node->isFolder()) [self expandAllUnder:kid expand:expand];
    [self markDirty];
}

- (void)ctxExpandAll:(NSMenuItem *)sender {
    [self expandAllUnder:sender.representedObject expand:YES];
}

- (void)ctxCollapseAll:(NSMenuItem *)sender {
    [self expandAllUnder:sender.representedObject expand:NO];
}

// ── Remove with confirmation (upstream OnRemove) ────────────────────────────

static int countDescendants(const FolderNode &folder) {
    int total = 0;
    for (const auto &child : folder.children) {
        total++;
        if (const auto *sub = dynamic_cast<const FolderNode *>(child.get()))
            total += countDescendants(*sub);
    }
    return total;
}

- (void)removeItemModel:(Node *)node {
    if (auto *folder = dynamic_cast<FolderNode *>(node)) {
        if (!folder->children.empty()) {
            NSAlert *alert = [[NSAlert alloc] init];
            alert.alertStyle = NSAlertStyleWarning;
            alert.messageText = [NSString
                stringWithFormat:@"Remove '%s' and %d item(s)?", folder->name.c_str(),
                                 countDescendants(*folder)];
            alert.informativeText = @"Files on disk will not be deleted.";
            [alert addButtonWithTitle:@"OK"];
            [alert addButtonWithTitle:@"Cancel"];
            if ([alert runModal] != NSAlertFirstButtonReturn) return;
        }
    }
    if (vtg::removeNode(node, *_root)) {
        [self rebuild];
        [self markDirty];
    }
}

// ── Drag & drop ─────────────────────────────────────────────────────────────

- (id<NSPasteboardWriting>)outlineView:(NSOutlineView *)ov
               pasteboardWriterForItem:(id)rawItem {
    VtgItem *item = rawItem;
    NSPasteboardItem *pb = [NSPasteboardItem new];
    [pb setString:@(item.node->id.c_str()) forType:kVtgDragType];
    return pb;
}

- (Node *)nodeForId:(const std::string &)nodeId {
    for (auto &pair : _itemForNode)
        if (pair.first->id == nodeId) return pair.first;
    return nullptr;
}

- (NSArray<VtgItem *> *)draggedItemsFromInfo:(id<NSDraggingInfo>)info {
    NSMutableArray<VtgItem *> *items = [NSMutableArray array];
    [info enumerateDraggingItemsWithOptions:0
                                    forView:self.outline
                                    classes:@[ [NSPasteboardItem class] ]
                              searchOptions:@{}
                                 usingBlock:^(NSDraggingItem *dragItem, NSInteger idx,
                                              BOOL *stop) {
                                   NSPasteboardItem *pb = dragItem.item;
                                   NSString *nodeId = [pb stringForType:kVtgDragType];
                                   if (!nodeId) return;
                                   Node *node = [self nodeForId:nodeId.UTF8String];
                                   if (!node) return;
                                   auto found = self->_itemForNode.find(node);
                                   if (found != self->_itemForNode.end())
                                       [items addObject:found->second];
                                 }];
    // Order by visible row (upstream OrderByVisiblePosition).
    [items sortUsingComparator:^NSComparisonResult(VtgItem *a, VtgItem *b) {
      NSInteger ra = [self.outline rowForItem:a], rb = [self.outline rowForItem:b];
      return ra < rb ? NSOrderedAscending : (ra > rb ? NSOrderedDescending : NSOrderedSame);
    }];
    return items;
}

- (NSDragOperation)outlineView:(NSOutlineView *)ov
                  validateDrop:(id<NSDraggingInfo>)info
                  proposedItem:(id)rawItem
            proposedChildIndex:(NSInteger)index {
    VtgItem *target = rawItem;
    // Dropping ON a file row: retarget to its container at its position.
    if (target && target.node && !target.node->isFolder() && index == NSOutlineViewDropOnItemIndex) {
        VtgItem *parent = [ov parentForItem:target];
        NSInteger childIdx = parent
                                 ? (NSInteger)[parent.kids indexOfObject:target]
                                 : (NSInteger)[self.topItems indexOfObject:target];
        [ov setDropItem:parent dropChildIndex:childIdx + 1];
        target = parent;
    }
    FolderNode *dest = (target && target.node && target.node->isFolder())
                           ? static_cast<FolderNode *>(target.node)
                           : _root;
    // Cyclic guard per dragged folder.
    for (VtgItem *dragged in [self draggedItemsFromInfo:info]) {
        if (dragged.node == dest) return NSDragOperationNone;
        if (auto *draggedFolder = dynamic_cast<FolderNode *>(dragged.node)) {
            // Destination inside the dragged folder's subtree?
            if (vtg::findContainer(*draggedFolder, dest)) return NSDragOperationNone;
        }
    }
    return NSDragOperationMove;
}

- (BOOL)outlineView:(NSOutlineView *)ov
         acceptDrop:(id<NSDraggingInfo>)info
               item:(id)rawItem
         childIndex:(NSInteger)index {
    VtgItem *target = rawItem;
    FolderNode *dest = (target && target.node && target.node->isFolder())
                           ? static_cast<FolderNode *>(target.node)
                           : _root;
    int insertAt = (index == NSOutlineViewDropOnItemIndex)
                       ? (int)dest->children.size()
                       : (int)index;

    NSArray<VtgItem *> *dragged = [self draggedItemsFromInfo:info];
    if (dragged.count == 0) return NO;

    std::vector<std::string> movedIds;
    int cursor = insertAt;
    for (VtgItem *item in dragged) {
        // Moving an earlier sibling down shifts indices; moveNode handles
        // clamping, and processing in visible order keeps results stable.
        if (vtg::moveNode(item.node, *dest, cursor, *_root)) {
            movedIds.push_back(item.node->id);
            cursor++;
        }
    }
    if (movedIds.empty()) return NO;

    self.selectedId = @(movedIds.front().c_str());
    [self rebuild];
    [self markDirty];

    // Re-select every moved node.
    NSMutableIndexSet *rows = [NSMutableIndexSet indexSet];
    for (const std::string &nodeId : movedIds) {
        Node *node = [self nodeForId:nodeId];
        auto found = node ? _itemForNode.find(node) : _itemForNode.end();
        if (found != _itemForNode.end()) {
            NSInteger row = [self.outline rowForItem:found->second];
            if (row >= 0) [rows addIndex:(NSUInteger)row];
        }
    }
    if (rows.count)
        [self.outline selectRowIndexes:rows byExtendingSelection:NO];
    return YES;
}

@end

// ── C API ───────────────────────────────────────────────────────────────────

NSView *vtgCreatePanelView(FolderNode *root, StateStore *store) {
    if (gController) return gController.container;
    gController = [[VtgController alloc] initWithRoot:root store:store];
    return [gController makeView];
}

void vtgPanelRefreshFromModel(void) {
    if (!gController) return;
    if (![NSThread isMainThread]) {
        dispatch_async(dispatch_get_main_queue(), ^{ vtgPanelRefreshFromModel(); });
        return;
    }
    [gController rebuild];
}
