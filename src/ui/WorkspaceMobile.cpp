// The touch presentation of a workspace window in air/OS Mobile (Mobile Kit).
//
// One window, two presentations: the desktop window keeps its documents,
// panes, project, terminal and Git state; in mobile mode its menu bar, tab
// strips, symbol bar and status line are hidden and Mobile Kit bars are shown:
//
//   phone (narrower than 15 touch targets): a top bar with Files (the project's
//   files, or the launcher), the file name, Undo, Redo, Find, the open files
//   and More; the editor; a row of extra keys above the on-screen keyboard.
//   The project's files are a page of their own.
//   tablet: the same top bar with a Files column toggle instead of the open
//   files button, the open files as a tab row under it, the project's files as
//   a column beside the editor.
//
// docs/mobile.md describes the layouts and how to test them.
#include "ui/Workspace.h"
#include "ui/Editor.h"
#include "ui/Explorer.h"
#include "ui/GitView.h"
#include "ui/Messages.h"
#include "ui/SymbolBar.h"
#include "ui/TabStrip.h"
#include "ui/TerminalPanel.h"
#include "ui/FileIcons.h"
#include "core/ColorTheme.h"
#include "ui/Mobile.h"
#include <Application.h>
#include <Bitmap.h>
#include <CardLayout.h>
#include <CheckBox.h>
#include <GroupLayout.h>
#include <LayoutBuilder.h>
#include <MenuBar.h>
#include <SplitView.h>
#include <StringView.h>
#include <TextControl.h>
#include <filesystem>

namespace kiri {
namespace mk=BMobileKit;
namespace {
enum:uint32 {
    kMobileBack='mbbk',kMobileSidebar='mbsd',kMobileEditor='mbed',kMobileFind='mbfn',kMobileFindText='mbft',
    kMobileFindDone='mbfd',kMobileReplaceText='mbrt',kMobileOptions='mbop',kMobileTabs='mbtb',kMobileMore='mbmo',
    kMobileTabSelect='mbts',kMobileTabClose='mbtc',kMobileKey='mbky',kMobileSheet='mbsh',kMobileSetSize='mbss',
    kMobileSetLanguage='mbsl',kMobileToggleOption='mbto',kMobileTerminal='mbte',kMobileGoTo='mbgo',kMobileGoToDone='mbgd'
};
// What an ActionSheet opened from More leads to.
enum:uint32 { kSheetMore=1,kSheetSettings,kSheetSize,kSheetTheme,kSheetLanguage,kSheetOptions,kSheetTabs };
BMessage* NewMessage(uint32 what) { return new BMessage(what); }
void SetVisible(BView* view,bool visible) {
    if(!view) return;
    bool hidden=view->IsHidden(view);
    if(visible && hidden) view->Show();else if(!visible && !hidden) view->Hide();
}
// No tool tips: a finger leaves the pointer over the button it tapped.
mk::MetalButton* GlyphButton(const char* name,mk::Glyph glyph,uint32 what) {
    return new mk::MetalButton(name,nullptr,NewMessage(what),mk::B_PLAIN_BUTTON,glyph);
}
// Undo and Redo: a curved arrow drawn like the kit's glyphs (it has none for these).
class HistoryButton:public mk::MetalButton {
public:
    HistoryButton(const char* name,bool redo,uint32 what):mk::MetalButton(name,nullptr,NewMessage(what),mk::B_PLAIN_BUTTON),fRedo(redo) {
    }
    BSize MinSize() override { return BLayoutUtils::ComposeSize(ExplicitMinSize(),BSize(mk::TargetSize(),mk::TargetSize())); }
    BSize MaxSize() override { return BLayoutUtils::ComposeSize(ExplicitMaxSize(),BSize(mk::TargetSize()*1.1f,mk::TargetSize())); }
    void Draw(BRect update) override {
        mk::MetalButton::Draw(update);
        const auto& skin=mk::CurrentSkin();rgb_color color=skin.controlText;if(!IsEnabled()) color.alpha=90;
        auto bounds=Bounds();float size=floorf(std::min(bounds.Width(),bounds.Height())*0.42f);
        BPoint middle((bounds.left+bounds.right)/2,(bounds.top+bounds.bottom)/2+size*0.1f);
        PushState();SetDrawingMode(B_OP_ALPHA);SetBlendingMode(B_PIXEL_ALPHA,B_ALPHA_OVERLAY);SetPenSize(std::max(2.f,size*0.14f));SetLineMode(B_ROUND_CAP,B_ROUND_JOIN);
        for(int pass=0;pass<2;++pass) {
            SetHighColor(pass==0?skin.controlEmboss:color);
            float r=size*0.5f;BPoint centre=middle+BPoint(0,pass==0?1:0);
            // An arc over the top that ends going down, with the head there:
            // on the left for Undo, on the right for Redo.
            StrokeArc(centre,r,r,fRedo?0:-20,200);
            BPoint tip(centre.x+(fRedo?r:-r),centre.y+size*0.05f);float head=size*0.3f;
            StrokeLine(tip,tip+BPoint(-head,-head));StrokeLine(tip,tip+BPoint(head,-head));
        }
        PopState();
    }
private:
    bool fRedo;
};
// Keys a code editor needs that a phone keyboard hides: Tab, the arrows and brackets.
struct ExtraKey { const char* label;const char* bytes; };
// In order of need: as many as fit the window's width at the kit's touch
// minimum (11 on a 720-pixel phone, 20 on a 1280-pixel tablet).
const ExtraKey kExtraKeys[]={{"Tab","\t"},{"←","\x1c"},{"↓","\x1f"},{"↑","\x1e"},{"→","\x1d"},{"{","{"},{"}","}"},{"(","("},{")",")"},{"[","["},{"]","]"},
    {";",";"},{"\"","\""},{"<","<"},{">",">"},{"=","="},{":",":"},{"'","'"},{"/","/"},{"\\","\\"},{"|","|"},{"&","&"},{"#","#"},{"_","_"}};
struct LanguageChoice { const char* name;const char* sample; };
const LanguageChoice kLanguages[]={{"Plain Text","file.txt"},{"C","file.c"},{"C++","file.cpp"},{"C#","file.cs"},{"CMake","CMakeLists.txt"},{"CSS","file.css"},
    {"Diff","file.diff"},{"Go","file.go"},{"HTML","file.html"},{"Java","file.java"},{"JavaScript","file.js"},{"JSON","file.json"},{"Lua","file.lua"},
    {"Makefile","Makefile"},{"Markdown","file.md"},{"Perl","file.pl"},{"PHP","file.php"},{"Python","file.py"},{"Ruby","file.rb"},{"Rust","file.rs"},
    {"Shell","file.sh"},{"SQL","file.sql"},{"Swift","file.swift"},{"TOML","file.toml"},{"TypeScript","file.ts"},{"XML","file.xml"},{"YAML","file.yaml"}};
const int32 kTextSizes[]={10,11,12,13,14,15,16,18,20,22,24,28};
// A phone's width: under 18 touch targets (810 px; a 720-pixel portrait screen at
// the default font size), single column with the files as a page of their own.
bool PhoneWidth(float width) { return width<mk::TargetSize()*18; }
// BSplitView::IsItemCollapsed answers from its last layout pass; the item's
// own visibility is current (the constructor collapses items unlaid).
bool Collapsed(BSplitView* split,int32 index) { auto* item=split->GetLayout()->ItemAt(index);return !item || !item->IsVisible(); }
std::string Shorten(const std::string& text,size_t limit) { return text.size()<=limit?text:text.substr(0,limit-1)+"…"; }
}

void Workspace::BuildMobile() {
    fMobileTop=new mk::MetalBar("mobile-top",mk::B_MOBILE_TOP_BAR);
    fMobileBack=new mk::MetalButton("mobile-back","Files",NewMessage(kMobileBack),mk::B_BACK_BUTTON);
    fMobileSidebarButton=GlyphButton("mobile-sidebar",mk::B_GLYPH_FOLDER,kMobileSidebar);
    fMobileTitle=new mk::TitleView("mobile-title","Kiri");
    fMobileUndo=new HistoryButton("mobile-undo",false,B_UNDO);
    fMobileRedo=new HistoryButton("mobile-redo",true,B_REDO);
    fMobileFindButton=GlyphButton("mobile-find",mk::B_GLYPH_SEARCH,kMobileFind);
    fMobileTabsButton=GlyphButton("mobile-tabs",mk::B_GLYPH_PAGES,kMobileTabs);
    fMobileMore=GlyphButton("mobile-more",mk::B_GLYPH_MORE,kMobileMore);
    fMobileEditorButton=new mk::MetalButton("mobile-editor","Editor",NewMessage(kMobileEditor));
    BLayoutBuilder::Group<>(fMobileTop->GroupLayout())
        .Add(fMobileBack).Add(fMobileSidebarButton).Add(fMobileTitle,1)
        .Add(fMobileUndo).Add(fMobileRedo).Add(fMobileFindButton).Add(fMobileTabsButton).Add(fMobileMore).Add(fMobileEditorButton);
    fMobileTabBar=new mk::TabBar("mobile-tab-bar",NewMessage(kMobileTabSelect),NewMessage(kMobileTabClose));
    // Find and replace: the query in the bar's search field, the replacement
    // under it. Both mirror the desktop find bar's fields, which the search
    // code reads.
    fMobileFind=new mk::MetalBar("mobile-find-bar",mk::B_MOBILE_TOP_BAR);
    fMobileFindText=new mk::SearchField("mobile-find-text","Find",NewMessage(kMobileFindText));
    fMobileFindStatus=new BStringView("mobile-find-status","");fMobileFindStatus->SetTruncation(B_TRUNCATE_END);
    fMobileFindStatus->SetExplicitMinSize(BSize(be_plain_font->StringWidth("999 matches"),B_SIZE_UNSET));
    fMobileFindStatus->SetExplicitMaxSize(BSize(be_plain_font->StringWidth("9999+ matches  "),B_SIZE_UNSET));
    // No invocation message: a BTextControl also invokes when it loses the focus.
    fMobileReplaceText=mk::TextField("mobile-replace-text","Replace:","",nullptr);
    fMobileReplaceText->SetModificationMessage(NewMessage(kMobileReplaceText));
    fMobileReplaceText->TextView()->SetExplicitMinSize(BSize(mk::TargetSize()*3,B_SIZE_UNSET));
    auto* previous=new mk::MetalButton("mobile-find-previous",nullptr,NewMessage(kFindPrevious),mk::B_PLAIN_BUTTON,mk::B_GLYPH_ARROW_BACK);
    auto* next=new mk::MetalButton("mobile-find-next",nullptr,NewMessage(kFindNext),mk::B_PLAIN_BUTTON,mk::B_GLYPH_ARROW_FORWARD);
    auto* done=new mk::MetalButton("mobile-find-done","Done",NewMessage(kMobileFindDone));
    auto* replace=new mk::MetalButton("mobile-replace","Replace",NewMessage(kReplace));
    auto* all=new mk::MetalButton("mobile-replace-all","All",NewMessage(kReplaceAll));
    auto* options=new mk::MetalButton("mobile-find-options","Aa",NewMessage(kMobileOptions));
    BLayoutBuilder::Group<>(fMobileFind->GroupLayout())
        .AddGroup(B_VERTICAL,0)
            .AddGroup(B_HORIZONTAL,B_USE_HALF_ITEM_SPACING).Add(fMobileFindText,1).Add(fMobileFindStatus).Add(previous).Add(next).Add(done).End()
            .AddGroup(B_HORIZONTAL,B_USE_HALF_ITEM_SPACING).Add(fMobileReplaceText,1).Add(options).Add(replace).Add(all).End()
        .End();
    // Go to Line: a number field in a bar (the desktop's prompt window is not
    // adopted by the shell and gets no keyboard).
    fMobileGoTo=new mk::MetalBar("mobile-goto-bar",mk::B_MOBILE_TOP_BAR);
    fMobileGoToText=mk::TextField("mobile-goto-text","Line:","",NewMessage(kMobileGoTo));
    BLayoutBuilder::Group<>(fMobileGoTo->GroupLayout()).Add(fMobileGoToText,1)
        .Add(new mk::MetalButton("mobile-goto-go","Go",NewMessage(kMobileGoTo))).Add(new mk::MetalButton("mobile-goto-cancel","Cancel",NewMessage(kMobileGoToDone)));
    fMobileKeys=new mk::MetalBar("mobile-keys",mk::B_MOBILE_BOTTOM_BAR);
    fMobileKeyRow=new mk::SegmentedControl("mobile-key-row",nullptr,true);
    fMobileKeyRow->SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED,B_SIZE_UNSET));
    fMobileKeys->GroupLayout()->AddView(fMobileKeyRow,1);
    for(BView* view:std::initializer_list<BView*>{fMobileTop,fMobileTabBar,fMobileFind,fMobileGoTo,fMobileKeys}) view->SetExplicitMinSize(BSize(mk::TargetSize()*6,B_SIZE_UNSET));
    auto* root=static_cast<BGroupLayout*>(GetLayout());
    int32 content=root->IndexOfView(fSidebarSplit);
    root->AddView(content,fMobileTop);root->AddView(content+1,fMobileTabBar);root->AddView(content+2,fMobileFind);root->AddView(content+3,fMobileGoTo);
    root->AddView(root->IndexOfView(fSidebarSplit)+1,fMobileKeys);
    for(BView* view:std::initializer_list<BView*>{fMobileTop,fMobileTabBar,fMobileFind,fMobileGoTo,fMobileKeys}) view->Hide();
}

void Workspace::SetMobileView(bool mobile) {
    if(!fMobileTop || mobile==fMobile) return;
    if(fMobileSheetWindow.IsValid()) fMobileSheetWindow.SendMessage(B_QUIT_REQUESTED);
    fMobile=mobile;
    auto* menu=FindView("menu");auto* sidebar=fSidebarSplit->ChildAt(0);
    if(mobile) {
        fDesktopFrame=Frame();
        fDesktopChrome.sidebar=!Collapsed(fSidebarSplit,0);fDesktopChrome.terminal=!Collapsed(fTerminalSplit,1);
        fDesktopChrome.problems=!Collapsed(fTerminalSplit,2);fDesktopChrome.find=!fFindBar->IsHidden(fFindBar);
        fDesktopChrome.mode=fModeLayout->VisibleIndex();
        SetVisible(menu,false);SetVisible(fStatus,false);SetVisible(fSymbolBar,false);SetVisible(fFindBar,false);
        fTerminalSplit->SetItemCollapsed(1,true);fTerminalSplit->SetItemCollapsed(2,true);fModeLayout->SetVisibleItem(int32(0));
        sidebar->SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED,B_SIZE_UNLIMITED));
        // The editor shrinks above the keyboard: the hidden Git card (a card
        // layout gives the visible card the largest card's minimum), terminal
        // and Files pane do not hold the content at their desktop minimum.
        for(BView* view:{static_cast<BView*>(fSidebarSplit),static_cast<BView*>(fTerminalSplit),fModeLayout->Owner(),sidebar,static_cast<BView*>(fGit)})
            view->SetExplicitMinSize(BSize(mk::TargetSize()*3,mk::TargetSize()*2));
        fExplorer->SetTouch(true);
        fMobileFiles=false;fMobileSidebar=!fProject.empty();fMobileCompact=PhoneWidth(Bounds().Width());
        // The shell sizes the window to its work area: no desktop minimum.
        SetFlags(Flags()&~B_AUTO_UPDATE_SIZE_LIMITS);SetSizeLimits(mk::TargetSize()*6,100000,mk::TargetSize()*6,100000);
        SetVisible(fMobileTop,true);
    } else {
        ShowMobileFind(false);
        for(BView* view:std::initializer_list<BView*>{fMobileTop,fMobileTabBar,fMobileFind,fMobileGoTo,fMobileKeys}) SetVisible(view,false);
        SetVisible(menu,true);SetVisible(fStatus,true);SetVisible(fSymbolBar,true);
        for(auto& pane:fPanes) SetVisible(pane->strip,true);
        sidebar->SetExplicitMaxSize(BSize(600,B_SIZE_UNLIMITED));
        for(BView* view:{static_cast<BView*>(fSidebarSplit),static_cast<BView*>(fTerminalSplit),fModeLayout->Owner(),static_cast<BView*>(fGit)})
            view->SetExplicitMinSize(BSize(B_SIZE_UNSET,B_SIZE_UNSET));
        sidebar->SetExplicitMinSize(BSize(170,150));
        fExplorer->SetTouch(false);
        fSidebarSplit->SetItemCollapsed(1,false);fSidebarSplit->SetItemCollapsed(0,!fDesktopChrome.sidebar);
        fTerminalSplit->SetItemCollapsed(1,!fDesktopChrome.terminal);fTerminalSplit->SetItemCollapsed(2,!fDesktopChrome.problems);
        fModeLayout->SetVisibleItem(fDesktopChrome.mode);
        if(fDesktopChrome.find) { SetVisible(fFindBar,true);RunFind(kFindChanged); }
        for(auto& pane:fPanes) for(auto& tab:pane->tabs) if(tab->editor) tab->editor->SetTouch(false);
        SetFlags(Flags()|B_AUTO_UPDATE_SIZE_LIMITS);SetSizeLimits(0,100000,0,100000);
        if(auto* layout=GetLayout()) layout->InvalidateLayout(true);
    }
    LayoutMobile();UpdateStatus();
}

void Workspace::MobileProjectOpened() {
    if(!fMobile) return;
    // Back on the desktop the project shows as Kiri shows a new one.
    fDesktopChrome.sidebar=true;fDesktopChrome.terminal=!fTerminal->Empty();
    fTerminalSplit->SetItemCollapsed(1,true);fMobileSidebar=true;fMobileFiles=false;
    LayoutMobile();
}

void Workspace::FrameResized(float width,float height) {
    BWindow::FrameResized(width,height);
    if(!fMobile) return;
    if(PhoneWidth(width)!=fMobileCompact) LayoutMobile();else UpdateKeyRow();
    // A sheet opened while the keyboard was up keeps to the bottom of the
    // window as the keyboard goes (or comes).
    BLooper* looper=nullptr;fMobileSheetWindow.Target(&looper);
    if(auto* sheet=dynamic_cast<BWindow*>(looper);sheet && sheet->LockLooperWithTimeout(100000)==B_OK) {
        auto frame=Frame();float height=std::min(sheet->Bounds().Height(),frame.Height());
        sheet->MoveTo(frame.left,frame.bottom-height);sheet->UnlockLooper();
    }
}

void Workspace::LayoutMobile() {
    if(!fMobile) return;
    fMobileCompact=PhoneWidth(Bounds().Width());
    bool project=!fProject.empty(),files=fMobileCompact && fMobileFiles && project;
    if(!project) fMobileFiles=false;
    auto* tab=CurrentTab();bool editing=!files && tab && tab->editor;
    // Phone: the project's files are a page instead of the editor; tablet: a column.
    if(fMobileCompact) { fSidebarSplit->SetItemCollapsed(0,!files);fSidebarSplit->SetItemCollapsed(1,files); }
    else { fSidebarSplit->SetItemCollapsed(1,false);fSidebarSplit->SetItemCollapsed(0,!(project && fMobileSidebar)); }
    SetVisible(fMobileSidebarButton,!fMobileCompact && project);
    fMobileSidebarButton->SetHighlighted(project && fMobileSidebar);
    for(BView* view:std::initializer_list<BView*>{fMobileUndo,fMobileRedo,fMobileFindButton}) SetVisible(view,!files);
    SetVisible(fMobileTabsButton,fMobileCompact && !files);
    SetVisible(fMobileEditorButton,files && tab);
    SetVisible(fMobileTabBar,!fMobileCompact && !files);
    if(files) { ShowMobileFind(false);SetVisible(fMobileGoTo,false); }
    SetVisible(fMobileKeys,editing);
    UpdateKeyRow();
    for(auto& pane:fPanes) SetVisible(pane->strip,false);
    fMobileTabs.clear();UpdateMobile();
}

void Workspace::UpdateKeyRow() {
    // A segment is at least 1.4 touch targets wide.
    float inset=be_plain_font->Size()*2;
    int32 count=std::clamp(int32((Bounds().Width()-inset)/ceilf(mk::TargetSize()*1.4f)),int32(5),int32(std::size(kExtraKeys)));
    if(fMobileKeyRow->CountSegments()==count) return;
    fMobileKeyRow->RemoveSegments();
    for(int32 i=0;i<count;++i) {
        auto* key=new BMessage(kMobileKey);key->AddString("bytes",kExtraKeys[i].bytes);
        fMobileKeyRow->AddSegment(kExtraKeys[i].label,mk::B_GLYPH_NONE,key);
    }
}

void Workspace::UpdateMobile() {
    if(!fMobile || !fMobileTop) return;
    for(auto& pane:fPanes) SetVisible(pane->strip,false);
    for(auto& pane:fPanes) for(auto& tab:pane->tabs) if(tab->editor) tab->editor->SetTouch(true);
    auto projectName=fProject.empty()?std::string():std::filesystem::path(fProject).filename().string();
    bool files=fMobileCompact && fMobileFiles && !fProject.empty();
    auto* tab=CurrentTab();auto* d=tab?ByID(tab->document):nullptr;
    std::string title=files?projectName:d?d->name+(tab->editor && tab->editor->Dirty()?" •":""):projectName.empty()?"Kiri":projectName;
    fMobileTitle->SetTitle(title.c_str());
    // Back leads up: from a file on a phone to its project's files, from there
    // (and on a tablet) to the launcher's recent files and folders.
    std::string back=fMobileCompact && !files && !projectName.empty()?Shorten(projectName,14):"Files";
    if(back!=fMobileBack->Label()) fMobileBack->SetLabel(back.c_str());
    auto* editor=tab?tab->editor:nullptr;
    fMobileUndo->SetEnabled(editor && editor->SendMessage(SCI_CANUNDO));fMobileRedo->SetEnabled(editor && editor->SendMessage(SCI_CANREDO));
    fMobileFindButton->SetEnabled(editor);
    fMobileFindButton->SetHighlighted(!fMobileFind->IsHidden(fMobileFind));
    fMobileTabsButton->SetGlyphText(fActivePane?std::to_string(fActivePane->tabs.size()).c_str():"0");
    bool editing=!files && editor;
    if(fMobileKeys->IsHidden(fMobileKeys)==editing) { SetVisible(fMobileKeys,editing); }
    // The tab row of the active pane, rebuilt only when it changed.
    std::string signature;
    if(fActivePane) for(auto& item:fActivePane->tabs) if(auto* document=ByID(item->document))
        signature+=std::to_string(item->id)+":"+document->name+(item->editor && item->editor->Dirty()?"*":"")+"\n";
    if(tab) signature+=std::to_string(tab->id);
    if(signature!=fMobileTabs) {
        fMobileTabs=signature;fMobileTabBar->RemoveTabs();
        if(fActivePane) for(auto& item:fActivePane->tabs) if(auto* document=ByID(item->document)) {
            auto icon=FileIcon(document->path.empty()?document->name:document->path);
            std::string name=document->name+(item->editor && item->editor->Dirty()?" •":"");
            fMobileTabBar->AddTab(item->id,name.c_str(),icon.get());
        }
        fMobileTabBar->SetSelected(tab?tab->id:0);
    }
}

void Workspace::ShowMobileFind(bool show) {
    if(!fMobileFind) return;
    auto* tab=CurrentTab();
    if(show && (!tab || !tab->editor)) show=false;
    if(show==!fMobileFind->IsHidden(fMobileFind)) { if(show) fMobileFindText->TextView()->MakeFocus(); return; }
    if(show) {
        SetVisible(fMobileGoTo,false);
        // Seed the query as the desktop bar does, from a one-line selection.
        auto* editor=tab->editor;auto start=editor->SendMessage(SCI_GETSELECTIONSTART),end=editor->SendMessage(SCI_GETSELECTIONEND);
        if(end>start && end-start<=1024 && editor->SendMessage(SCI_LINEFROMPOSITION,start)==editor->SendMessage(SCI_LINEFROMPOSITION,end)) {
            std::string text(end-start+1,'\0');Sci_TextRangeFull range{{Sci_Position(start),Sci_Position(end)},text.data()};
            editor->SendMessage(SCI_GETTEXTRANGEFULL,0,reinterpret_cast<sptr_t>(&range));text.resize(end-start);
            fFindText->SetText(text.c_str());
        }
        fMobileFindText->SetText(fFindText->Text());fMobileReplaceText->SetText(fReplaceText->Text());fMobileQuery=fFindText->Text();
        SetVisible(fMobileFind,true);fMobileFindText->TextView()->MakeFocus();fMobileFindText->TextView()->SelectAll();
        RunFind(kFindChanged);
    } else {
        SetVisible(fMobileFind,false);
        for(auto& document:fDocuments) if(document->editor) document->editor->ClearSearchHighlights();
        if(tab && tab->editor && fMobile) tab->editor->MakeFocus();
    }
    UpdateMobile();
}

void Workspace::MobileFindStatus(const std::string& status) {
    if(fMobileFindStatus) fMobileFindStatus->SetText(status.c_str());
}

void Workspace::MobileKey(const BMessage& message) {
    auto* tab=CurrentTab();const char* bytes=nullptr;
    if(!tab || !tab->editor || message.FindString("bytes",&bytes)!=B_OK || !bytes || !*bytes) return;
    // A key typed as a keyboard would: Kiri's indentation, completion and
    // undo grouping see it like any other. In the find or replace field it
    // goes there (brackets for a regular expression).
    BView* target=tab->editor->Target();
    if(auto* field=dynamic_cast<BTextView*>(CurrentFocus());field && !fMobileFind->IsHidden(fMobileFind)) {
        for(BView* parent=field->Parent();parent;parent=parent->Parent()) if(parent==fMobileFind) { target=field;break; }
    }
    BMessage key(B_KEY_DOWN);key.AddInt64("when",system_time());key.AddInt32("modifiers",0);
    key.AddInt32("key",0);key.AddInt32("raw_char",static_cast<unsigned char>(bytes[0]));
    for(const char* c=bytes;*c;++c) key.AddInt8("byte",*c);
    key.AddString("bytes",bytes);
    if(!target->IsFocus()) target->MakeFocus();
    PostMessage(&key,target);
}

void Workspace::MobileSheet(uint32 which) {
    if(fMobileSheetWindow.IsValid()) fMobileSheetWindow.SendMessage(B_QUIT_REQUESTED);
    auto* tab=CurrentTab();auto* d=tab?ByID(tab->document):nullptr;auto* editor=tab?tab->editor:nullptr;
    auto sheetMessage=[](uint32 sheet) { BMessage message(kMobileSheet);message.AddInt32("sheet",sheet);return message; };
    auto check=[](bool on,const std::string& label) { return (on?"✓ ":"")+label; };
    mk::ActionSheet* sheet=nullptr;
    switch(which) {
        case kSheetMore: {
            sheet=new mk::ActionSheet(this,d?d->name.c_str():"Kiri");
            sheet->AddActivity("New File",mk::B_GLYPH_ADD,BMessage(kNewFile));
            {BMessage open(kOpenFile);open.AddBool("file_picker",true);sheet->AddActivity("Open File",mk::B_GLYPH_FOLDER,open);}
            sheet->AddActivity("Open Folder",mk::B_GLYPH_FOLDER,BMessage(kOpenProject));
            sheet->AddActivity("Settings",mk::B_GLYPH_MORE,sheetMessage(kSheetSettings));
            if(editor) {
                sheet->AddAction("Save",BMessage(kSave));
                sheet->AddAction("Save As…",BMessage(kSaveAs));
            }
            bool dirty=false;for(auto& document:fDocuments) if(document->editor && document->editor->Dirty()) dirty=true;
            if(dirty) sheet->AddAction("Save All",BMessage(kSaveAll));
            if(editor) {
                sheet->AddAction("Go to Line…",BMessage(kGoToLine));
                sheet->AddAction(("Language: "+editor->Language()+"…").c_str(),sheetMessage(kSheetLanguage));
            }
            if(!fProject.empty()) {
                sheet->AddAction("Open Quickly…",BMessage(kQuickOpen));
                sheet->AddAction("Search Project…",BMessage(kProjectSearch));
                if(!fMobileCompact) sheet->AddAction(Collapsed(fTerminalSplit,1)?"Show Terminal":"Hide Terminal",BMessage(kMobileTerminal));
            }
            if(d) {BMessage close(kCloseTab);close.AddBool("current_tab",true);sheet->AddAction(("Close "+d->name).c_str(),close,mk::B_ACTION_DESTRUCTIVE);}
            break;
        }
        case kSheetSettings: {
            sheet=new mk::ActionSheet(this,"Settings");
            sheet->AddAction(("Text Size: "+std::to_string(fEditorSettings.fontSize)+" pt…").c_str(),sheetMessage(kSheetSize));
            sheet->AddAction(("Theme: "+fEditorSettings.Colors().name+"…").c_str(),sheetMessage(kSheetTheme));
            if(editor) {
                sheet->AddAction(check(editor->SendMessage(SCI_GETWRAPMODE)!=SC_WRAP_NONE,"Word Wrap").c_str(),BMessage(kWrap));
                sheet->AddAction(check(editor->SendMessage(SCI_GETVIEWWS)!=SCWS_INVISIBLE,"Show Whitespace").c_str(),BMessage(kShowWhitespace));
            }
            BMessage preview(kPreviewTabs);sheet->AddAction(check(fPreviewTabs,"Preview Tabs").c_str(),preview);
            break;
        }
        case kSheetSize: {
            sheet=new mk::ActionSheet(this,"Text Size");
            for(int32 size:kTextSizes) { BMessage choice(kMobileSetSize);choice.AddInt32("size",size);sheet->AddAction(check(size==fEditorSettings.fontSize,std::to_string(size)+" pt").c_str(),choice); }
            break;
        }
        case kSheetTheme: {
            sheet=new mk::ActionSheet(this,"Theme");
            auto current=fEditorSettings.Colors().name;
            const auto& themes=BuiltinColorThemes();
            for(size_t i=0;i<themes.size();++i) { BMessage choice(kTheme);choice.AddInt32("index",i);sheet->AddAction(check(themes[i].name==current,themes[i].name).c_str(),choice); }
            break;
        }
        case kSheetLanguage: {
            if(!editor) return;
            sheet=new mk::ActionSheet(this,"Language");
            for(const auto& language:kLanguages) { BMessage choice(kMobileSetLanguage);choice.AddString("sample",language.sample);sheet->AddAction(check(editor->Language()==language.name,language.name).c_str(),choice); }
            break;
        }
        case kSheetOptions: {
            sheet=new mk::ActionSheet(this,"Find Options");
            const std::pair<BCheckBox*,const char*> options[]={{fMatchCase,"Match Case"},{fRegex,"Regular Expression"},{fWholeWord,"Whole Word"},{fInSelection,"In Selection"}};
            for(int32 i=0;i<4;++i) { BMessage toggle(kMobileToggleOption);toggle.AddInt32("option",i);sheet->AddAction(check(options[i].first->Value(),options[i].second).c_str(),toggle); }
            break;
        }
        case kSheetTabs: {
            if(!fActivePane) return;
            sheet=new mk::ActionSheet(this,"Open Files");
            for(auto& item:fActivePane->tabs) if(auto* document=ByID(item->document)) {
                BMessage select(kMobileTabSelect);select.AddInt64("id",item->id);
                sheet->AddAction(check(item.get()==tab,document->name+(item->editor && item->editor->Dirty()?" •":"")).c_str(),select);
            }
            sheet->AddActivity("New File",mk::B_GLYPH_ADD,BMessage(kNewFile));
            {BMessage open(kOpenFile);open.AddBool("file_picker",true);sheet->AddActivity("Open File",mk::B_GLYPH_FOLDER,open);}
            if(d) {BMessage close(kCloseTab);close.AddBool("current_tab",true);sheet->AddAction(("Close "+d->name).c_str(),close,mk::B_ACTION_DESTRUCTIVE);}
            break;
        }
        default:return;
    }
    fMobileSheetWindow=BMessenger(sheet);sheet->Open();
}

bool Workspace::MobileMessage(BMessage* message) {
    switch(message->what) {
        case mk::B_MOBILE_VIEW_CHANGED:SetMobileView(message->GetBool("mobile",false));return true;
        case kMobileBack:
            if(fMobileCompact && !fMobileFiles && !fProject.empty()) { fMobileFiles=true;LayoutMobile();fExplorer->MakeFocus();RevealActiveFile(); }
            else be_app->PostMessage(kShowLauncher);
            return true;
        case kMobileEditor:fMobileFiles=false;LayoutMobile();if(auto* tab=CurrentTab()) tab->view->MakeFocus();return true;
        case kMobileSidebar:fMobileSidebar=!fMobileSidebar;LayoutMobile();return true;
        case kMobileFind:ShowMobileFind(fMobileFind->IsHidden(fMobileFind));return true;
        case kMobileFindDone:ShowMobileFind(false);return true;
        case kGoToLine: {
            if(!fMobile) return false;
            auto* tab=CurrentTab();if(!tab || !tab->editor) return true;
            ShowMobileFind(false);
            auto line=tab->editor->SendMessage(SCI_LINEFROMPOSITION,tab->editor->SendMessage(SCI_GETCURRENTPOS))+1;
            fMobileGoToText->SetText(std::to_string(line).c_str());SetVisible(fMobileGoTo,true);
            fMobileGoToText->MakeFocus();fMobileGoToText->TextView()->SelectAll();
            return true;
        }
        case kMobileGoTo:case kMobileGoToDone: {
            // (the field also invokes when it loses the focus after Cancel)
            if(fMobileGoTo->IsHidden(fMobileGoTo)) return true;
            if(message->what==kMobileGoTo && *fMobileGoToText->Text()) { BMessage go(kGoToResult);go.AddString("value",fMobileGoToText->Text());PostMessage(&go); }
            SetVisible(fMobileGoTo,false);
            if(auto* tab=CurrentTab();tab && tab->editor) tab->editor->MakeFocus();
            return true;
        }
        case kMobileFindText: {
            const char* text="";message->FindString("text",&text);
            // The field sends its text as it changes and again on Enter: the
            // same text twice is Enter, which finds the next match.
            if(fMobileQuery==text) { PostMessage(kFindNext);return true; }
            fMobileQuery=text;fFindText->SetText(text);RunFind(kFindChanged);return true;
        }
        case kMobileReplaceText:fReplaceText->SetText(fMobileReplaceText->Text());return true;
        case kMobileOptions:MobileSheet(kSheetOptions);return true;
        case kMobileToggleOption: {
            BCheckBox* options[]={fMatchCase,fRegex,fWholeWord,fInSelection};int32 index=message->GetInt32("option",-1);
            if(index<0 || index>3) return true;
            options[index]->SetValue(!options[index]->Value());RunFind(index==3?kFindScope:kFindChanged);return true;
        }
        case kMobileTabs:MobileSheet(kSheetTabs);return true;
        case kMobileMore:MobileSheet(kSheetMore);return true;
        case kMobileSheet:MobileSheet(message->GetInt32("sheet",0));return true;
        case kMobileTabSelect:case kMobileTabClose: {
            int64 id=message->GetInt64("id",0);if(!fActivePane) return true;
            for(size_t i=0;i<fActivePane->tabs.size();++i) if(fActivePane->tabs[i]->id==id) { if(message->what==kMobileTabSelect) SelectTab(i);else CloseTab(i);break; }
            fMobileTabs.clear();UpdateMobile();return true;
        }
        case kMobileKey:MobileKey(*message);return true;
        case kMobileSetSize:fEditorSettings.fontSize=message->GetInt32("size",fEditorSettings.fontSize);ApplyTheme();SaveSettings();return true;
        case kMobileSetLanguage: {
            auto* tab=CurrentTab();const char* sample=nullptr;if(!tab || !tab->editor || message->FindString("sample",&sample)!=B_OK) return true;
            for(auto& pane:fPanes) for(auto& item:pane->tabs) if(item->document==tab->document && item->editor) { item->editor->SetLanguage(sample);item->editor->ApplySettings(fEditorSettings); }
            UpdateStatus();mk::ShowToast(this,tab->editor->Language().c_str(),mk::B_GLYPH_CHECK);return true;
        }
        case kMobileTerminal:
            if(Collapsed(fTerminalSplit,1)) { if(fTerminal->Empty()) NewTerminal();else fTerminalSplit->SetItemCollapsed(1,false); }
            else fTerminalSplit->SetItemCollapsed(1,true);
            return true;
        case kOpenFile:
            // A file chosen in the files page opens over it.
            if(fMobile && fMobileFiles && message->HasString("path")) { fMobileFiles=false;LayoutMobile(); }
            return false;
        default:return false;
    }
}
}
