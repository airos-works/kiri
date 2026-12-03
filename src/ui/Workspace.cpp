#include "ui/Workspace.h"
#include "ui/SymbolBar.h"
#include "ui/Editor.h"
#include "ui/Explorer.h"
#include "ui/GitView.h"
#include "ui/Messages.h"
#include "ui/PreviewView.h"
#include "ui/MarkdownView.h"
#include "ui/TabStrip.h"
#include "ui/TerminalPanel.h"
#include "ui/RefreshButton.h"
#include "ui/PreferencesWindow.h"
#include "ui/FileIcons.h"
#include "ui/RecentItems.h"
#include "ui/Mobile.h"
#include <Alert.h>
#include <Application.h>
#include <Button.h>
#include <CardLayout.h>
#include <CheckBox.h>
#include <Clipboard.h>
#include <Directory.h>
#include <Entry.h>
#include <File.h>
#include <FilePanel.h>
#include <FindDirectory.h>
#include <LayoutBuilder.h>
#include <ListView.h>
#include <MenuBar.h>
#include <MenuItem.h>
#include <MenuField.h>
#include <MessageRunner.h>
#include <MessageFilter.h>
#include <NodeMonitor.h>
#include <Path.h>
#include <ScrollView.h>
#include <SplitView.h>
#include <StringItem.h>
#include "ui/ProblemsView.h"
#include <StringView.h>
#include <TextControl.h>
#include <TextView.h>
#include <TranslationUtils.h>
#include <algorithm>
#include <optional>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <ctime>
#include <unistd.h>

namespace kiri {
namespace fs=std::filesystem;
namespace {
class SearchInputKeys:public BMessageFilter {
public:
    SearchInputKeys(BWindow* window,uint32 accept,BListView* results=nullptr)
        :BMessageFilter(B_KEY_DOWN),fTarget(window),fAccept(accept),fResults(results) {}
    filter_result Filter(BMessage* message,BHandler**) override {
        const char* bytes=nullptr;if(message->FindString("bytes",&bytes)!=B_OK || !bytes || !*bytes) return B_DISPATCH_MESSAGE;
        if(bytes[0]==B_ENTER) { fTarget.SendMessage(fAccept);return B_SKIP_MESSAGE; }
        if(!fResults || (bytes[0]!=B_UP_ARROW && bytes[0]!=B_DOWN_ARROW)) return B_DISPATCH_MESSAGE;
        // Step between results, over the disabled file headings; stop at the
        // ends. Without a selection, Down starts at the first result, Up at the last.
        int32 step=bytes[0]==B_DOWN_ARROW?1:-1,count=fResults->CountItems(),current=fResults->CurrentSelection();
        int32 index=current<0?(step>0?0:count-1):current+step;
        while(index>=0 && index<count && !fResults->ItemAt(index)->IsEnabled()) index+=step;
        if(index>=0 && index<count) { fResults->Select(index);fResults->ScrollToSelection(); }
        return B_SKIP_MESSAGE;
    }
private:BMessenger fTarget;uint32 fAccept;BListView* fResults;
};
class SearchItem:public BStringItem {
public:
    SearchItem(const char* text,const Theme* theme):BStringItem(text),fTheme(theme) {}
    void Update(BView* owner,const BFont* font) override { BStringItem::Update(owner,font);SetHeight(28); }
    void DrawItem(BView* owner,BRect frame,bool) override {
        owner->SetHighColor(IsSelected()?fTheme->selection:fTheme->panel);owner->FillRect(frame);owner->SetLowColor(owner->HighColor());owner->SetHighColor(IsSelected()?fTheme->selectionText:fTheme->text);
        BString label(Text());owner->TruncateString(&label,B_TRUNCATE_END,frame.Width()-16);owner->DrawString(label.String(),BPoint(frame.left+8,frame.top+19));
    }
private:const Theme* fTheme;
};
class PromptWindow:public BWindow {
public:
    PromptWindow(BWindow* owner,const char* title,const char* label,uint32 command,const Theme& theme)
        :BWindow(BRect(0,0,400,100),title,B_TITLED_WINDOW_LOOK,B_FLOATING_APP_WINDOW_FEEL,B_NOT_RESIZABLE|B_AUTO_UPDATE_SIZE_LIMITS),fTarget(owner),fCommand(command) {
        fText=new BTextControl("value",label,"",new BMessage(kPromptAccept));
        auto* accept=new BButton("accept","Go",new BMessage(kPromptAccept));auto* cancel=new BButton("cancel","Cancel",new BMessage(kPromptCancel));
        auto* panel=new BView("go to line panel",B_WILL_DRAW);
        BLayoutBuilder::Group<>(panel,B_VERTICAL,10).SetInsets(15).Add(fText).AddGroup(B_HORIZONTAL).AddGlue().Add(cancel).Add(accept);
        BLayoutBuilder::Group<>(this,B_VERTICAL,0).Add(panel);
        for(int32 i=0;i<CountChildren();++i) ThemeView(ChildAt(i),theme);
        fText->SetTarget(this);accept->SetTarget(this);cancel->SetTarget(this);SetDefaultButton(accept);AddShortcut(B_ESCAPE,0,new BMessage(kPromptCancel));CenterIn(owner->Frame());fText->MakeFocus();Show();
    }
    void MessageReceived(BMessage* msg) override {
        if(msg->what==kPromptAccept) { BMessage result(fCommand);result.AddString("value",fText->Text());fTarget.SendMessage(&result);PostMessage(B_QUIT_REQUESTED); }
        else if(msg->what==kPromptCancel) PostMessage(B_QUIT_REQUESTED);else BWindow::MessageReceived(msg);
    }
private:BTextControl* fText;BMessenger fTarget;uint32 fCommand;
};
class SearchWindow:public BWindow {
public:
    SearchWindow(BWindow* owner,std::string root,std::shared_ptr<ProjectIndexSlot> slot,bool search,const Theme& theme,bool preview)
        :BWindow(BRect(0,0,700,420),search?"Search Project":"Open Quickly",B_TITLED_WINDOW_LOOK,B_FLOATING_APP_WINDOW_FEEL,B_AUTO_UPDATE_SIZE_LIMITS),
        fTarget(owner),fRoot(std::move(root)),fSlot(std::move(slot)),fIndex(fSlot->Get()),fSearch(search),fTheme(theme) {
        // BTextControl also invokes when edited text loses focus. Accept only
        // explicit Enter presses, so moving to another field cannot open a result.
        fQuery=new BTextControl("query","", "",nullptr);fQuery->SetModificationMessage(new BMessage(kQueryChanged));
        fResults=new BListView("results");fResults->SetInvocationMessage(new BMessage(kQueryResult));
        if(preview) fResults->SetSelectionMessage(new BMessage(kQueryPreview));
        fResults->SetExplicitMinSize(BSize(480,240));fQuery->TextView()->AddFilter(new SearchInputKeys(this,kQueryResult,fResults));
        fStatus=new BStringView("search status",search?"Search text in project files":"Type part of a file path");fStatus->SetTruncation(B_TRUNCATE_END);fStatus->SetExplicitMinSize(BSize(200,24));
        auto* panel=new BView("search panel",B_WILL_DRAW);
        auto layout=BLayoutBuilder::Group<>(panel,B_VERTICAL,8).SetInsets(12);
        layout.Add(fQuery);
        if(search) {
            fCase=new BCheckBox("project case","Case",new BMessage(kQueryChanged));
            fRegex=new BCheckBox("project regex","Regex",new BMessage(kQueryChanged));
            fWord=new BCheckBox("project word","Whole Word",new BMessage(kQueryChanged));
            fIgnored=new BCheckBox("project ignored","Include ignored files",new BMessage(kQueryChanged));
            fFolders=new BTextControl("folders","Folders","",new BMessage(kQueryChanged));
            fInclude=new BTextControl("include","Include","",new BMessage(kQueryChanged));
            fExclude=new BTextControl("exclude","Exclude","",new BMessage(kQueryChanged));
            fReplacement=new BTextControl("project replacement","Replace","",nullptr);
            fReplacement->TextView()->AddFilter(new SearchInputKeys(this,kProjectReplace));
            fFolders->SetToolTip("Project-relative folders separated by semicolons: src;tests");
            fInclude->SetToolTip("Semicolon-separated globs: *.cpp;*.h. * spans folders; **/ also matches the project root.");
            fExclude->SetToolTip("Exclude globs, for example: generated/*;*.min.js");
            for(auto* field:{fFolders,fInclude,fExclude}) { field->SetModificationMessage(new BMessage(kQueryChanged));field->SetTarget(this); }
            for(auto* box:{fCase,fRegex,fWord,fIgnored}) box->SetTarget(this);
            fReplacement->SetTarget(this);
            auto* replace=new BButton("preview replacement","Preview Replace…",new BMessage(kProjectReplace));replace->SetTarget(this);
            layout.AddGroup(B_HORIZONTAL,8).Add(fCase).Add(fRegex).Add(fWord).Add(fIgnored).AddGlue().End()
                .Add(fFolders).AddGroup(B_HORIZONTAL,8).Add(fInclude).Add(fExclude).End()
                .AddGroup(B_HORIZONTAL,8).Add(fReplacement).Add(replace).End();
        }
        layout.Add(new BScrollView("results scroll",fResults,0,false,true,B_NO_BORDER)).Add(fStatus);
        BLayoutBuilder::Group<>(this,B_VERTICAL,0).Add(panel);
        fQuery->SetTarget(this);fResults->SetTarget(this);for(int32 i=0;i<CountChildren();++i) ThemeView(ChildAt(i),theme);fJobs=std::make_unique<AsyncQueue>(BMessenger(this));
        ResizeTo(850,search?570:420);AddShortcut(B_ESCAPE,0,new BMessage(kPromptCancel));CenterIn(owner->Frame());fQuery->MakeFocus();Query();Show();
    }
    ~SearchWindow() override { fTimer.reset();fJobs.reset();while(auto* item=fResults->RemoveItem(int32(0))) delete item; }
    void MessageReceived(BMessage* message) override {
        if(message->what==kWorkDone) fJobs->Drain();
        else if(message->what==kWindowTheme) {
            EditorSettings settings;settings.ReadFrom(*message);fTheme=settings.Colors();ThemeWindow(this,*message);
            fResults->Invalidate();
        }
        else if(message->what==kPromptCancel) PostMessage(B_QUIT_REQUESTED);
        else if(message->what==kQueryChanged || message->what==kProjectUpdated) {
            // Project search reads files again for every update; a growing
            // index snapshot only concerns quick-open.
            if(message->what==kProjectUpdated && fSearch && message->GetBool("index_only",false)) return;
            if(message->what==kProjectUpdated) { fIndex=fSlot->Get();if(message->GetBool("membership",false)) fIgnoredIndex.reset(); }
            fJobs->Cancel("query");
            ++fGeneration;fMatches.clear();fRows.clear();while(auto* item=fResults->RemoveItem(int32(0))) delete item;fStatus->SetText("Searching disk…");BMessage request(kProjectSearch);fTimer=std::make_unique<BMessageRunner>(BMessenger(this),&request,120000,1);
        } else if(message->what==kProjectSearch) Query();
        else if(message->what==kProjectReplace && fSearch) {
            auto options=Options();BMessage request(kProjectReplace);
            request.AddString("root",fRoot.c_str());request.AddString("query",options.query.c_str());request.AddString("replacement",fReplacement->Text());
            request.AddString("folders",options.folders.c_str());request.AddString("include",options.include.c_str());request.AddString("exclude",options.exclude.c_str());
            request.AddBool("case",options.matchCase);request.AddBool("regex",options.regex);request.AddBool("word",options.wholeWord);request.AddBool("ignored",options.includeIgnored);
            fTarget.SendMessage(&request);
        } else if(message->what==kQueryResult || message->what==kQueryPreview) {
            int32 selected=fResults->CurrentSelection();
            if(selected<0) for(size_t i=0;i<fRows.size();++i) if(fRows[i]>=0) { selected=i;break; }
            if(selected>=0 && selected<int32(fRows.size()) && fRows[selected]>=0) {
                auto& match=fMatches[fRows[selected]];BMessage request(kOpenFile);request.AddString("path",(fs::path(fRoot)/match.path).c_str());
                // Search results jump to their match; Open Quickly opens the file as it is.
                request.AddString("search_project",fRoot.c_str());if(fSearch) { request.AddInt64("line",match.line);request.AddInt64("column",match.column); }
                request.AddBool("preview",message->what==kQueryPreview);fTarget.SendMessage(&request);if(message->what==kQueryResult) PostMessage(B_QUIT_REQUESTED);
            }
        } else BWindow::MessageReceived(message);
    }
private:
    ProjectSearchOptions Options() const {
        ProjectSearchOptions options;options.query=fQuery->Text();
        if(fSearch) { options.matchCase=fCase->Value();options.regex=fRegex->Value();options.wholeWord=fWord->Value();options.includeIgnored=fIgnored->Value();
            options.folders=fFolders->Text();options.include=fInclude->Text();options.exclude=fExclude->Text(); }
        return options;
    }
    void Query() {
        auto options=Options();auto generation=++fGeneration;auto root=fRoot;auto index=fIndex;bool search=fSearch;
        // A blank query searches nothing, so it lists nothing on disk either.
        if(search && options.query.empty()) { fJobs->Cancel("query");fStatus->SetText("Search text in project files");fStatus->SetToolTip(static_cast<const char*>(nullptr));return; }
        if(search && options.includeIgnored) index=fIgnoredIndex;
        fStatus->SetText(search?"Searching files on disk…":"Finding paths…");
        fJobs->Submit([this,options,generation,root,index,search](const auto& cancel) mutable {
            // Both use the workspace's completed index instead of walking the
            // project per query; file contents are still read for each search.
            // Quick-open also accepts a partial index while a large project is
            // still being indexed. Search walks itself only for ignored files
            // (cached until the project's membership changes) or while the
            // workspace index is incomplete.
            if(search && (!index || index->partial)) index=std::make_shared<ProjectIndex>(IndexProject(root,&cancel,500000,options.includeIgnored));
            else if(!search && index->paths.empty() && !index->partial) index=std::make_shared<ProjectIndex>(IndexProject(root,&cancel,500000,false));
            SearchResult result;
            if(search) result=SearchProject(root,*index,options,&cancel);
            else for(auto& path:QuickOpen(*index,options.query)) result.matches.push_back({path,"",1,1,0,0,{}});
            return [this,result=std::move(result),generation,search,index,options] {
                if(generation!=fGeneration) return;
                while(auto* item=fResults->RemoveItem(int32(0))) delete item;
                fMatches=result.matches;fRows.clear();std::string previous;
                if(search && options.includeIgnored) fIgnoredIndex=index;else if(!index->partial) fIndex=index;
                for(size_t i=0;i<fMatches.size();++i) {
                    const auto& match=fMatches[i];
                    if(search && previous!=match.path) { auto* header=new SearchItem(match.path.c_str(),&fTheme);header->SetEnabled(false);fResults->AddItem(header);fRows.push_back(-1);previous=match.path; }
                    std::string label=search?"    "+std::to_string(match.line)+":"+std::to_string(match.column)+"    "+match.text:match.path;
                    fResults->AddItem(new SearchItem(label.c_str(),&fTheme));fRows.push_back(int(i));
                }
                if(!fRows.empty()) fResults->Select(search?1:0);
                std::string status=search?"Disk only · "+result.Summary():std::to_string(fMatches.size())+" files";
                if(index->truncated) status+=" · index limit: 500,000 files";
                if(index->partial) status+=" · indexing project…";
                if(!index->error.empty()) status+=" · "+index->error;
                fStatus->SetText(status.c_str());fStatus->SetToolTip(status.c_str());
            };
        },"query",[this,generation](const std::string& error){if(generation==fGeneration) fStatus->SetText(error.c_str());});
    }
    BMessenger fTarget;std::string fRoot;std::shared_ptr<ProjectIndexSlot> fSlot;std::shared_ptr<ProjectIndex> fIndex,fIgnoredIndex;bool fSearch;Theme fTheme;
    BTextControl* fQuery;BListView* fResults;BStringView* fStatus;
    BTextControl *fFolders=nullptr,*fInclude=nullptr,*fExclude=nullptr,*fReplacement=nullptr;
    BCheckBox *fCase=nullptr,*fRegex=nullptr,*fWord=nullptr,*fIgnored=nullptr;
    std::vector<int> fRows;
    std::vector<SearchMatch> fMatches;std::unique_ptr<AsyncQueue> fJobs;std::unique_ptr<BMessageRunner> fTimer;int64 fGeneration=0;
};
}

Workspace::Workspace(const std::string& settingsDirectory,bool restoreSession,const std::string& sessionDirectory):BWindow(BRect(40,70,1235,755),"Kiri",B_TITLED_WINDOW,B_ASYNCHRONOUS_CONTROLS|B_AUTO_UPDATE_SIZE_LIMITS) {
    BPath settings;find_directory(B_USER_SETTINGS_DIRECTORY,&settings);settings.Append("Kiri");
    fSettings=settingsDirectory.empty()?settings.Path():settingsDirectory;create_directory(fSettings.c_str(),0755);
    fSessionDirectory=sessionDirectory.empty()?fSettings:sessionDirectory;create_directory(fSessionDirectory.c_str(),0700);
    RecentItems(fSettings).Load();
    fLanguageTools.Load(fSettings);
    try { auto data=ReadFile(fSettings+"/search-history.json",nullptr,128*1024);if(data.ok()) { auto history=Json::parse(data.bytes);for(const auto& item:history) { if(item.is_string() && fRecentQueries.size()<20) fRecentQueries.push_back(item.get<std::string>()); } } }catch(...) {}
    fJobs=std::make_unique<AsyncQueue>(BMessenger(this),2);
    fBrowseJobs=std::make_unique<AsyncQueue>(BMessenger(this),2);
    fProjectJobs=std::make_unique<AsyncQueue>(BMessenger(this),1);
    fLoaderFactory=std::make_unique<Editor>();
    fRecoveryDirectory=fSessionDirectory+"/recovery";create_directory(fRecoveryDirectory.c_str(),0700);
    fSessionToken=std::to_string(time(nullptr))+"-"+std::to_string(getpid())+"-"+std::to_string(system_time());
    RegisterEditWorkspace(true);
    fRecoveryJobs=std::make_unique<AsyncQueue>(BMessenger(this));
    fExplorer=new Explorer();fExplorer->requestDirectory=[this](std::string path){LoadDirectory(path);};
    fRefresh=new RefreshButton(new BMessage(kRefresh));
    auto* sidebar=new BView("sidebar",0);
    BLayoutBuilder::Group<>(sidebar,B_VERTICAL,6).SetInsets(0,8,0,0)
        .AddGroup(B_HORIZONTAL,6).SetInsets(12,0,12,0).Add(new BStringView("files title","FILES"),0).Add(fRefresh,0).AddGlue().End()
        .Add(new BScrollView("explorer scroll",fExplorer,0,false,true,B_NO_BORDER));
    fLayout=std::make_unique<LayoutNode>();fLayout->pane=CreatePane();
    fActivePane=fLayout->pane;
    fPaneHost=new BView("editor panes",0);
    BLayoutBuilder::Group<>(fPaneHost,B_VERTICAL,0).Add(fLayout->View());
    fFindBar=new BView("find bar",0);fFindText=new BTextControl("find text","Find","",new BMessage(kFindNext));
    fReplaceText=new BTextControl("replace text","Replace","",new BMessage(kReplace));
    fMatchCase=new BCheckBox("case","Case",new BMessage(kFindChanged));
    fRegex=new BCheckBox("regex","Regex",new BMessage(kFindChanged));
    fWholeWord=new BCheckBox("whole word","Whole Word",new BMessage(kFindChanged));
    fInSelection=new BCheckBox("in selection","In Selection",new BMessage(kFindScope));
    fFindText->SetModificationMessage(new BMessage(kFindChanged));
    fFindHistory=new BMenuField("find history","",new BMenu("Recent"));
    for(const auto& recent:fRecentQueries) { auto* message=new BMessage(kFindHistory);message->AddString("query",recent.c_str());auto* item=new BMenuItem(recent.c_str(),message);item->SetTarget(this);fFindHistory->Menu()->AddItem(item); }
    fFindStatus=new BStringView("find status","");fFindStatus->SetTruncation(B_TRUNCATE_END);fFindStatus->SetExplicitMinSize(BSize(120,20));
    fReplaceText->SetToolTip("Regex replacement: $0..$99, ${name}, $$, \\n, \\r, \\t, \\\\. Literal mode uses the exact replacement text.");
    BLayoutBuilder::Group<>(fFindBar,B_VERTICAL,4).SetInsets(8,5,8,5)
        .AddGroup(B_HORIZONTAL,5).Add(fFindText).Add(fReplaceText)
            .Add(new BButton("previous","‹",new BMessage(kFindPrevious))).Add(new BButton("next","›",new BMessage(kFindNext)))
            .Add(new BButton("replace one","Replace",new BMessage(kReplace))).Add(new BButton("replace all","All",new BMessage(kReplaceAll)))
            .Add(new BButton("hide find","×",[]{auto* hide=new BMessage(kFind);hide->AddBool("hide",true);return hide;}())).End()
        .AddGroup(B_HORIZONTAL,8).Add(fMatchCase).Add(fRegex).Add(fWholeWord).Add(fInSelection).Add(fFindHistory).Add(fFindStatus).AddGlue();
    auto* editorPanel=new BView("editor panel",0);
    fExternalBar=new BView("external change bar",0);
    fExternalStatus=new BStringView("external change status","");fExternalStatus->SetTruncation(B_TRUNCATE_END);fExternalStatus->SetExplicitMinSize(BSize(150,22));
    fExternalCompare=new BButton("compare external","Compare…",new BMessage(kExternalCompare));
    fExternalReload=new BButton("reload external","Reload Disk",new BMessage(kExternalReload));
    fExternalKeep=new BButton("keep external","Keep Editing",new BMessage(kExternalKeep));
    BLayoutBuilder::Group<>(fExternalBar,B_VERTICAL,3).SetInsets(8,4,8,4).Add(fExternalStatus)
        .AddGroup(B_HORIZONTAL,6).Add(fExternalCompare).Add(fExternalReload).Add(fExternalKeep).AddGlue();
    fSymbolBar=new SymbolBar();
    BLayoutBuilder::Group<>(editorPanel,B_VERTICAL,0).Add(fExternalBar).Add(fSymbolBar).Add(fFindBar).Add(fPaneHost);
    fFindBar->Hide();fExternalBar->Hide();
    fGit=new GitView();auto* modes=new BView("workspace modes",0);fModeLayout=new BCardLayout();modes->SetLayout(fModeLayout);fModeLayout->AddView(editorPanel);fModeLayout->AddView(fGit);
    fTerminal=new TerminalPanel();
    fTerminalSplit=new BSplitView(B_VERTICAL,1);fTerminalSplit->AddChild(modes);fTerminalSplit->AddChild(fTerminal);
    fProblems=new ProblemsView();fTerminalSplit->AddChild(fProblems);fTerminalSplit->SetItemCollapsed(2,true);
    fTerminalSplit->SetItemWeight(fTerminalSplit->GetLayout()->ItemAt(0),.74f);fTerminalSplit->SetItemWeight(fTerminalSplit->GetLayout()->ItemAt(1),.26f);
    fTerminalSplit->SetItemWeight(fTerminalSplit->GetLayout()->ItemAt(2),.4f);
    fSidebarSplit=new BSplitView(B_HORIZONTAL,1);fSidebarSplit->AddChild(sidebar);fSidebarSplit->AddChild(fTerminalSplit);
    fSidebarSplit->SetItemWeight(fSidebarSplit->GetLayout()->ItemAt(0),.20f);fSidebarSplit->SetItemWeight(fSidebarSplit->GetLayout()->ItemAt(1),.80f);
    sidebar->SetExplicitMinSize(BSize(170,150));sidebar->SetExplicitMaxSize(BSize(600,B_SIZE_UNLIMITED));
    fStatus=new BStringView("status","Ready");fStatus->SetExplicitMinSize(BSize(200,25));
    auto* menu=BuildMenus();
    BLayoutBuilder::Group<>(this,B_VERTICAL,0).Add(menu).Add(fSidebarSplit).Add(fStatus);
    for(int32 i=0;i<CountChildren();++i) ThemeView(ChildAt(i),Theme::Builtins()[0]);
    ResizeTo(1195,685);
    RestoreSettings(restoreSession);ApplyTheme();
    menu->FindItem(kPreviewTabs)->SetMarked(fPreviewTabs);
    BMessage pulse(kPulse);fPulse=std::make_unique<BMessageRunner>(BMessenger(this),&pulse,2000000);
    BMessage languages(kLanguageTick);fLanguageTimer=std::make_unique<BMessageRunner>(BMessenger(this),&languages,150000);
    if(fProject.empty()) {
        fProjectPanesDeferred=true;fSidebarSplit->SetItemCollapsed(0,true);fTerminalSplit->SetItemCollapsed(1,true);
    } else if(fTerminal->Empty()) NewTerminal(false);
    BMessage opened(kWorkspaceOpened);opened.AddMessenger("workspace",BMessenger(this));be_app->PostMessage(&opened);
    // air/OS Mobile: the touch presentation (WorkspaceMobile.cpp).
    BuildMobile();
    BMobileKit::PrepareWindow(this,[this](bool mobile) { SetMobileView(mobile); });
}
Workspace::~Workspace() {
    for(auto& d:fDocuments) if(d->settingsWindow.IsValid()) d->settingsWindow.SendMessage(B_QUIT_REQUESTED);
    fExternalTimer.reset();stop_watching(BMessenger(this));for(auto& d:fDocuments) if(d->externalWindow.IsValid()) d->externalWindow.SendMessage(B_QUIT_REQUESTED);
    RegisterEditWorkspace(false);
    BMessage closed(kWorkspaceClosed);closed.AddMessenger("workspace",BMessenger(this));be_app->PostMessage(&closed);
    for(auto& window:fSearchWindows) if(window.IsValid()) window.SendMessage(B_QUIT_REQUESTED);
    if(fEditWindow.IsValid()) fEditWindow.SendMessage(B_QUIT_REQUESTED);
    if(fRenameWindow.IsValid()) fRenameWindow.SendMessage(B_QUIT_REQUESTED);
    if(fPreferencesWindow.IsValid()) fPreferencesWindow.SendMessage(B_QUIT_REQUESTED);
    if(fLanguageToolsWindow.IsValid()) fLanguageToolsWindow.SendMessage(B_QUIT_REQUESTED);
    fDetachTimer.reset();fLanguageTimer.reset();for(auto& entry:fServers) if(entry.second.client) entry.second.client->Stop();fServers.clear();
    fPulse.reset();fRecoveryTimer.reset();fRecoveryJobs.reset();
    // A project walk or listing blocked on a slow volume never holds the
    // window open: every lane is cancelled together and waits a bounded time.
    for(auto* queue:{fProjectJobs.get(),fBrowseJobs.get(),fJobs.get()}) if(queue) queue->Stop();
    if(fProjectJobs) fProjectJobs->StopAndWait();fProjectJobs.reset();
    if(fBrowseJobs) fBrowseJobs->StopAndWait();fBrowseJobs.reset();
    // Retired servers finish on this queue and can post during shutdown. Keep
    // the queue pointer valid until those workers have returned.
    if(fJobs) fJobs->StopAndWait();fJobs.reset();
}
void Workspace::RecordJump() {
    if(fNavigating) return;
    auto* tab=CurrentTab();auto* d=Current();if(!tab || !d || !tab->editor) return;
    Location here{d->id,fActivePane->id,d->path,tab->editor->SendMessage(SCI_GETCURRENTPOS),tab->editor->SendMessage(SCI_GETANCHOR),tab->editor->SendMessage(SCI_GETFIRSTVISIBLELINE)};
    if(!fBack.empty() && fBack.back().document==here.document && fBack.back().caret==here.caret && fBack.back().anchor==here.anchor) return;
    fBack.push_back(std::move(here));if(fBack.size()>100) fBack.pop_front();
    fForward.clear(); // a new jump ends the old forward branch
}
bool Workspace::GoToLocation(const Location& location) {
    // The same document if it is still open, else the file at that path.
    Document* d=ByID(location.document);if(d && d->path!=location.path) d=nullptr;
    if(!d && !location.path.empty()) for(auto& document:fDocuments) if(document->path==location.path) d=document.get();
    auto* pane=FindPane(location.pane);if(!pane) pane=fActivePane;
    auto restore=[this,location](Editor* editor) {
        if(!editor) return;auto length=editor->SendMessage(SCI_GETLENGTH);
        editor->SendMessage(SCI_SETSEL,std::min<int64>(location.anchor,length),std::min<int64>(location.caret,length));
        editor->SendMessage(SCI_SETFIRSTVISIBLELINE,location.firstLine);editor->MakeFocus();
    };
    fNavigating=true;
    if(d) { ShowDocument(*pane,*d,0,0,false,true,true);restore(CurrentTab()?CurrentTab()->editor:nullptr);fNavigating=false;return true; }
    if(location.path.empty()) { fNavigating=false;return false; } // a closed untitled document
    auto paneID=pane->id;
    fPendingRequests[location.path].push_back([this,location,paneID,restore] {
        auto* pane=FindPane(paneID);if(!pane) return;
        for(auto& tab:pane->tabs) if(auto* document=ByID(tab->document);document && document->path==location.path) { restore(tab->editor);return; }
    });
    OpenFile(location.path,0,0,true,false,paneID);fNavigating=false;return true;
}
void Workspace::Navigate(int direction) {
    auto& from=direction<0?fBack:fForward;auto& to=direction<0?fForward:fBack;
    if(from.empty()) { Notice(direction<0?"No earlier location.":"No later location.");return; }
    auto* tab=CurrentTab();auto* d=Current();
    std::optional<Location> here;
    if(tab && d && tab->editor) here=Location{d->id,fActivePane->id,d->path,tab->editor->SendMessage(SCI_GETCURRENTPOS),tab->editor->SendMessage(SCI_GETANCHOR),tab->editor->SendMessage(SCI_GETFIRSTVISIBLELINE)};
    while(!from.empty()) {
        auto target=from.back();from.pop_back();
        if(GoToLocation(target)) { if(here) to.push_back(*here);return; }
    }
    Notice("The earlier locations are no longer available.");
}
bool Workspace::InProject(const std::string& path) const {
    if(path.empty() || fProject.empty() || path.size()<=fProject.size() || path.compare(0,fProject.size(),fProject)!=0) return false;
    return fProject.back()=='/' || path[fProject.size()]=='/';
}
void Workspace::RevealActiveFile() {
    auto* d=Current();
    if(!d || !InProject(d->path)) { Notice("Reveal Active File works for saved files inside the project folder.");return; }
    if(fSidebarSplit->IsItemCollapsed(0)) fSidebarSplit->SetItemCollapsed(0,false);
    fExplorer->Reveal(d->path);
}
void Workspace::MenusBeginning() {
    BWindow::MenusBeginning();
    if(auto* bar=dynamic_cast<BMenuBar*>(FindView("menu"))) if(auto* item=bar->FindItem(kRevealFile)) { auto* d=Current();item->SetEnabled(d && InProject(d->path)); }
}
void Workspace::WindowActivated(bool active) {
    BWindow::WindowActivated(active);
    if(active) { BMessage message(kWorkspaceActivated);message.AddMessenger("workspace",BMessenger(this));be_app->PostMessage(&message); }
}

BMenuBar* Workspace::BuildMenus() {
    auto* bar=new BMenuBar("menu");
    auto add=[](BMenu* menu,const char* title,uint32 what,char key=0,uint32 modifiers=0) {
        auto* message=new BMessage(what);
        if(what==kCloseTab || what==kCloseTerminal || what==kToggleTerminal || what==kKeepTab) message->AddBool("current_tab",true);
        if(what==kOpenFile) message->AddBool("file_picker",true);
        menu->AddItem(new BMenuItem(title,message,key,modifiers));
    };
    auto* file=new BMenu("File");add(file,"New File",kNewFile,'N');add(file,"Open File…",kOpenFile,'O');add(file,"Open Folder…",kOpenProject,'O',B_SHIFT_KEY);add(file,"Show Launcher…",kShowLauncher);file->AddSeparatorItem();
    add(file,"Save",kSave,'S');add(file,"Save As…",kSaveAs,'S',B_SHIFT_KEY);add(file,"Save All",kSaveAll);add(file,"Close Tab",kCloseTab,'W');add(file,"Keep Open",kKeepTab,'K');add(file,"Reopen Closed Tab",kReopenTab,'W',B_SHIFT_KEY);file->AddSeparatorItem();add(file,"Quit",kQuitApplication,'Q');bar->AddItem(file);
    auto* edit=new BMenu("Edit");add(edit,"Undo",B_UNDO,'Z');add(edit,"Redo",B_REDO,'Z',B_SHIFT_KEY);edit->AddSeparatorItem();add(edit,"Cut",B_CUT,'X');add(edit,"Copy",B_COPY,'C');add(edit,"Paste",B_PASTE,'V');add(edit,"Paste Without Reindenting",kPasteVerbatim);add(edit,"Select All",B_SELECT_ALL,'A');edit->AddSeparatorItem();
    add(edit,"Format with Prettier",kFormatPrettier);add(edit,"Complete Code",kComplete);add(edit,"Rename Symbol…",kRenameSymbol);add(edit,"Undo Last Project Edit…",kEditUndo);add(edit,"Language Tools…",kShowLanguageTools);
    edit->AddSeparatorItem();add(edit,"Document Settings…",kDocumentSettings);add(edit,"Preferences…",kShowPreferences,',');bar->AddItem(edit);
    auto* view=new BMenu("View");add(view,"Show / Hide Files",kToggleSidebar,'B');add(view,"Reveal Active File",kRevealFile,'J');add(view,"Show / Hide Terminal",kToggleTerminal,'`');add(view,"Problems",kToggleProblems,'M',B_SHIFT_KEY);add(view,"Source Control",kToggleGit,'G',B_SHIFT_KEY);view->AddSeparatorItem();
    add(view,"Split Right",kSplitRight,'\\');add(view,"Split Down",kSplitDown,'\\',B_SHIFT_KEY);
    add(view,"Focus Next Pane",kNextPane,']',B_CONTROL_KEY);add(view,"Focus Previous Pane",kPreviousPane,'[',B_CONTROL_KEY);add(view,"Close Pane",kClosePane);
    add(view,"Preview Tabs",kPreviewTabs);view->FindItem(kPreviewTabs)->SetMarked(fPreviewTabs);add(view,"Minimap",kToggleMinimap);view->FindItem(kToggleMinimap)->SetMarked(fEditorSettings.minimap);view->AddSeparatorItem();
    add(view,"Markdown Preview",kMarkdownPreview,'V',B_SHIFT_KEY);add(view,"Focus Markdown Preview",kMarkdownFocus,'V',B_CONTROL_KEY);view->AddSeparatorItem();
    fThemes=ThemeMenu("Color Theme",kTheme,0);fThemes->SetLabelFromMarked(false);
    view->AddItem(fThemes);add(view,"Zoom In",kZoomIn,'+');add(view,"Zoom Out",kZoomOut,'-');add(view,"Word Wrap",kWrap);add(view,"Show Whitespace",kShowWhitespace);bar->AddItem(view);
    auto* search=new BMenu("Search");add(search,"Find / Replace",kFind,'F');add(search,"Find Next",kFindNext,'E');add(search,"Find Previous",kFindPrevious,'E',B_SHIFT_KEY);add(search,"Open Quickly…",kQuickOpen,'P');add(search,"Search Project…",kProjectSearch,'F',B_SHIFT_KEY);add(search,"Go to Line…",kGoToLine,'G');add(search,"Go to Symbol…",kBrowseSymbols,'R',B_SHIFT_KEY);add(search,"Back",kNavigateBack,'[');add(search,"Forward",kNavigateForward,']');search->AddSeparatorItem();add(search,"Next Problem",kNextProblem);add(search,"Previous Problem",kPreviousProblem);add(search,"Restart Language Servers",kRestartLanguages);search->AddSeparatorItem();add(search,"Compare External Changes…",kExternalCompare);add(search,"Open External Backups…",kExternalBackups);bar->AddItem(search);
    auto* git=new BMenu("Git");add(git,"Show Source Control",kToggleGit);add(git,"File History",kFileHistory);add(git,"Copy GitHub Permalink",kCopyPermalink,'L',B_SHIFT_KEY);git->AddSeparatorItem();add(git,"Refresh",kGitRefresh);add(git,"Fetch",kGitFetch);add(git,"Pull (Fast-forward Only)",kGitPull);add(git,"Push",kGitPush);bar->AddItem(git);
    auto* term=new BMenu("Terminal");add(term,"New Terminal",kNewTerminal,'T',B_SHIFT_KEY);add(term,"Close Terminal",kCloseTerminal);term->AddSeparatorItem();add(term,"Show / Hide",kToggleTerminal);bar->AddItem(term);
    return bar;
}
Workspace::Document* Workspace::ByID(int64 id) { for(auto& document:fDocuments) if(document->id==id) return document.get();return nullptr; }
void Workspace::Notice(const std::string& text) { fStatus->SetText(text.c_str());fStatus->SetToolTip(text.c_str()); }
void Workspace::UpdateStatus() {
    UpdateExternalBar();UpdateMobile();
    auto* d=Current();
    if(fSessionDirectory!=fSettings) {
        auto title=d?d->name+" — Kiri":std::string("Kiri");if(title!=Title()) SetTitle(title.c_str());
    }
    if(!d) { Notice(fProject.empty()?"Open a folder to begin":fProject+" · "+(fIndexRunning?"indexing… ":"")+std::to_string(fIndex->paths.size())+" indexed files");return; }
    std::string status=d->path.empty()?d->name:d->path;
    if(d->saving) status+="  ·  Saving…";
    else if(d->external) status+="  ·  Changed on disk — compare, reload, or keep editing";
    else if(d->editor) {
        auto position=d->editor->SendMessage(SCI_GETCURRENTPOS);
        status+="  ·  Ln "+std::to_string(d->editor->SendMessage(SCI_LINEFROMPOSITION,position)+1)+", Col "+std::to_string(d->editor->SendMessage(SCI_GETCOLUMN,position)+1);
        status+="  ·  "+d->editor->Language()+"  ·  UTF-8";
        status+=d->editor->SendMessage(SCI_GETEOLMODE)==0?"  CRLF":d->editor->SendMessage(SCI_GETEOLMODE)==1?"  CR":"  LF";
    }
    if(d->editor) {auto style=d->editor->EffectiveStyle();status+=std::string("  ·  ")+(style.indentation.tabs?"Tabs ":"Spaces ")+std::to_string(style.indentation.indentWidth);if(!style.warning.empty()) status+="  ·  EditorConfig warning";Notice(status);fStatus->SetToolTip((status+"\n\n"+style.origin+(style.warning.empty()?"":"\n\n"+style.warning)+(style.notes.empty()?"":"\n\n"+style.notes)).c_str());}
    else Notice(status);
}
void Workspace::NewFile() {
    auto document=std::make_unique<Document>();document->id=fNextID++;document->name="Untitled "+std::to_string(document->id);
    document->editor=new Editor();document->editor->SetText("");document->editor->ApplySettings(fEditorSettings);document->view=document->editor;
    int index=AddTab(*fActivePane,*document,false,true);fDocuments.push_back(std::move(document));SelectTab(index);SaveSettings();
}
void Workspace::NewTerminal(bool focus) {
    if(focus) ++fFocusSerial;
    fTerminalSplit->SetItemCollapsed(1,false);
    fTerminal->NewTerminal(fProject.empty()?"/boot/home":fProject,focus);
}
void Workspace::FinishTerminalClose() {
    if(!fTerminal->Empty()) return;
    fTerminalSplit->SetItemCollapsed(1,true);
    FocusWorkspace();
}
void Workspace::FocusWorkspace() {
    if(fModeLayout->VisibleIndex()==1) fGit->FindView("changes")->MakeFocus();
    else if(auto* document=Current();document && document->editor) document->editor->MakeFocus();
    else if(auto* focus=CurrentFocus()) focus->MakeFocus(false);
}

void Workspace::OpenProject(const std::string& input) {
    if(fApplyingEdit) { Notice("Wait for the project edit to finish before changing projects.");return; }
    auto path=CanonicalPath(input);std::error_code error;
    if(!fs::is_directory(path,error)) { Notice("Cannot open that folder.");return; }
    if(!fRestoring) RememberRecent(path,true);
    bool changed=fProject!=path;
    if(changed) {
        ResetLanguages();++fEditSerial;++fRenameSerial;fJobs->Cancel("replace-preview");fJobs->Cancel("rename-snapshots");
        for(auto& window:fSearchWindows) if(window.IsValid()) window.SendMessage(B_QUIT_REQUESTED);fSearchWindows.clear();
        if(fEditWindow.IsValid() && !fApplyingEdit) fEditWindow.SendMessage(B_QUIT_REQUESTED);
    }
    fProject=path;++fGeneration;fGitRoot.clear();fExplorer->Clear();fGit->SetRepository("");
    // Abandon the previous project's walks and listings; the lanes are free for this one.
    fProjectJobs->CancelAll();fBrowseJobs->CancelAll();fListingsInFlight.clear();fIndexRunning=fIndexStale=false;++fIndexSerial;
    auto empty=std::make_shared<ProjectIndex>();empty->partial=true;fIndex=empty;fIndexSlot->Set(empty);
    stop_watching(BMessenger(this));fWatchedNodes.clear();fProjectMonitor=std::make_shared<ProjectMonitor>(path);fMonitorPending=false;fMonitorPriority.clear();
    SetTitle((fs::path(path).filename().string()+" — Kiri").c_str());
    Notice("Opening project…");auto generation=fGeneration;
    LoadDirectory(path);
    // Repository discovery is quick and must not wait for a large walk.
    fJobs->Submit([this,path,generation](const auto& cancel) {
        auto result=GitRepository(path).Run({"rev-parse","--show-toplevel"},&cancel);
        auto root=result.ok()?result.output:std::string();while(!root.empty() && (root.back()=='\n' || root.back()=='\r')) root.pop_back();
        return [this,root,result,generation] {
            if(generation!=fGeneration) return;
            fGitRoot=root;fGit->SetRepository(root,result.ok()?"":result.diagnostic());UpdateStatus();SaveSettings();
        };
    },"project");
    RefreshIndex();
    if(fProjectPanesDeferred) {
        fProjectPanesDeferred=false;fSidebarSplit->SetItemCollapsed(0,false);
        if(fTerminal->Empty()) { NewTerminal(false);MobileProjectOpened();return; }
    }
    // A project change gets a fresh shell without interrupting existing tabs.
    if(changed && !fTerminal->Empty()) NewTerminal(fTerminal->OwnsFocus());
    MobileProjectOpened();
}
void Workspace::LoadDirectory(const std::string& path) {
    // Requests for a folder that is being listed coalesce into one more
    // listing after it, however many change notifications arrive.
    if(auto found=fListingsInFlight.find(path);found!=fListingsInFlight.end()) { found->second=true;return; }
    fListingsInFlight[path]=false;
    auto generation=fGeneration;bool root=path==fProject;
    fBrowseJobs->Submit([this,path,generation,root](const auto& cancel) {
        auto result=ListDirectory(path,&cancel);
        return [this,result=std::move(result),path,generation,root] {
            if(generation!=fGeneration) return;
            auto found=fListingsInFlight.find(path);bool again=found!=fListingsInFlight.end() && found->second;if(found!=fListingsInFlight.end()) fListingsInFlight.erase(found);
            if(root) fExplorer->SetRoot(path,result);else fExplorer->AddListing(path,result);
            if(again) LoadDirectory(path);
        };
    });
}
void Workspace::RefreshIndex() {
    if(fProject.empty()) return;
    // One walk at a time. A request during a walk runs once after it, so a
    // slow volume is never rescanned in a loop and nothing waits behind it.
    if(fIndexRunning) { fIndexStale=true;return; }
    fIndexRunning=true;fIndexStale=false;
    auto path=fProject;auto generation=fGeneration;auto serial=++fIndexSerial;auto monitor=fProjectMonitor;auto post=fProjectJobs->Poster();
    fProjectJobs->Submit([this,path,generation,serial,monitor,post](const auto& cancel) {
        // Changes older than this walk are in it; the change scan only needs to
        // report newer ones in directories it has not listed before.
        if(monitor) monitor->SetIndexTime(int64_t(time(nullptr))-2);
        auto progress=[this,post,generation,serial](const ProjectIndex& partial) {
            auto snapshot=std::make_shared<ProjectIndex>(partial);
            post([this,snapshot,generation,serial] { if(generation==fGeneration && serial==fIndexSerial && fIndexRunning) SetIndex(snapshot,false); });
        };
        auto index=std::make_shared<ProjectIndex>(IndexProject(path,&cancel,500000,false,progress));
        return [this,index,generation,serial] {
            if(generation!=fGeneration || serial!=fIndexSerial) return;
            fIndexRunning=false;SetIndex(index,true);
            if(fIndexStale) RefreshIndex();else PollProject();
        };
    },"index",[this,generation,serial](const std::string& error) {
        if(generation!=fGeneration || serial!=fIndexSerial) return;
        fIndexRunning=false;Notice("Project index: "+error);if(fIndexStale) RefreshIndex();
    });
}
void Workspace::SetIndex(std::shared_ptr<ProjectIndex> index,bool complete) {
    fIndex=std::move(index);fIndexSlot->Set(fIndex);
    // Partial snapshots only refresh quick-open; project search re-reads files.
    RefreshSearchWindows(!complete,complete);
    if(!Current()) UpdateStatus();
}
void Workspace::DrainJobs() {
    for(auto* queue:{fJobs.get(),fBrowseJobs.get(),fProjectJobs.get(),fRecoveryJobs.get()}) if(queue) queue->Drain();
}
void Workspace::OpenFile(const std::string& input,size_t line,size_t column,bool activate,bool preview,int64 paneID,bool focusEditor) {
    if(fApplyingEdit || EditPathBusy(input)) { Notice("Wait for the project edit to finish before opening this file.");return; }
    auto* pane=paneID?FindPane(paneID):fActivePane;if(!pane) return;paneID=pane->id;
    if(fRestoring && fRestoringDrafts) { if(std::find(fRestorePaths.begin(),fRestorePaths.end(),input)==fRestorePaths.end()) fRestorePaths.push_back(input);return; }
    preview=preview && fPreviewTabs;PromotePreviews();
    if(activate && !preview) RecordJump();
    auto paneSerial=++pane->openSerial;auto focus=activate?++fFocusSerial:0;
    // Activating an open document by its own path reads no metadata.
    for(auto& document:fDocuments) if(document->path==input) { ActivateOpen(*pane,*document,line,column,activate,preview,focusEditor);return; }
    // Resolving the path and its size can stall on a slow or unreachable
    // volume: do it on a worker, then continue here (the loader for the
    // file's size is created by this window's editor factory).
    ++fResolvingOpens;
    fJobs->Submit([this,input,line,column,activate,preview,paneID,focusEditor,paneSerial,focus](const auto&) {
        auto path=CanonicalPath(input);auto size=StatFile(path).size;
        return [this,path,size,line,column,activate,preview,paneID,focusEditor,paneSerial,focus] {
            --fResolvingOpens;auto* pane=FindPane(paneID);
            if(pane && (!preview || pane->openSerial==paneSerial)) OpenResolved(path,size,line,column,activate,preview,paneID,focusEditor,paneSerial,focus);
            else FinishRestore();
        };
    },{},[this](const std::string& error){--fResolvingOpens;Notice("Open failed: "+error);FinishRestore();});
}
void Workspace::ActivateOpen(Pane& pane,Document& document,size_t line,size_t column,bool activate,bool preview,bool focusEditor) {
    auto* d=&document;
    if(activate) RememberRecent(d->path,false);
    if(activate && !preview && d->external && d->editor) {
        BMessage compare(kExternalCompare);compare.AddInt64("document",d->id);ResolveExternal(compare);
    }
    ShowDocument(pane,*d,line,column,preview,activate,focusEditor);SaveSettings();
}
void Workspace::OpenResolved(const std::string& path,uint64_t size,size_t line,size_t column,bool activate,bool preview,int64 paneID,bool focusEditor,int64 paneSerial,int64 focus) {
    auto* pane=FindPane(paneID);if(!pane) return;
    for(auto& document:fDocuments) if(document->path==path) { ActivateOpen(*pane,*document,line,column,activate,preview,focusEditor);FinishRestore();return; }
    if(fPendingOpen.count(path)) {
        fPendingRequests[path].push_back([this,path,line,column,activate,preview,paneID,focusEditor,paneSerial] {
            auto* pane=FindPane(paneID);if(pane && (!preview || pane->openSerial==paneSerial)) OpenFile(path,line,column,activate,preview,paneID,focusEditor);
        });return;
    }
    fPendingOpen.insert(path);Notice("Opening "+path+"…");
    auto* original=Current();auto originalID=original?original->id:0,originalRevision=original && original->editor?original->editor->InputRevision():0;
    auto loader=fLoaderFactory->CreateLoader(size>8*1024*1024);
    fJobs->Submit([this,path,line,column,loader,activate,preview,paneID,paneSerial,focusEditor,focus,originalID,originalRevision](const auto& cancel) {
        struct Loaded { FileData data;std::shared_ptr<BBitmap> image;DocumentConfig config; };
        auto loaded=std::make_shared<Loaded>();
        std::string extension=fs::path(path).extension().string();for(auto& c:extension) c=std::tolower(static_cast<unsigned char>(c));
        const std::set<std::string> imageTypes={".png",".jpg",".jpeg",".gif",".bmp",".webp",".tga",".ico",".tif",".tiff",".icns"};
        if(imageTypes.count(extension)) { loaded->image.reset(BTranslationUtils::GetBitmap(path.c_str()));loaded->data.stamp=StatFile(path); }
        if(!loaded->image) {
            if(!loader->loader) loaded->data.error="Not enough memory to open this document.";
            else loaded->data=ReadFile(path,&cancel,1024ULL*1024*1024,[&](std::string_view chunk){return loader->loader->AddData(chunk.data(),chunk.size())==SC_STATUS_OK;});
            if(loaded->data.ok()) loaded->config=ReadDocumentConfig(path,&cancel);
        }
        return [this,path,line,column,loaded,loader,activate,preview,paneID,paneSerial,focusEditor,focus,originalID,originalRevision] {
            fPendingOpen.erase(path);
            auto requests=std::move(fPendingRequests[path]);fPendingRequests.erase(path);
            auto finish=[&] { for(auto& request:requests) request();FinishRestore();SaveSettings(); };
            auto* pane=FindPane(paneID);
            if(!loaded->data.ok()) {
                // Restoring a session reports a missing file in the status bar only.
                Notice(loaded->data.error);if(!preview && activate) (new BAlert("Open File",loaded->data.error.c_str(),"OK"))->Go();FinishRestore();return;
            }
            if(!pane || (preview && pane->openSerial!=paneSerial)) { finish();return; }
            auto d=std::make_unique<Document>();d->id=fNextID++;d->path=path;d->name=fs::path(path).filename().string();d->stamp=loaded->data.stamp;
            if(loaded->image) {
                d->view=new PreviewView(loaded->image,d->name,d->stamp.size);
                static_cast<PreviewView*>(d->view)->ApplyTheme(fEditorSettings.Colors());
            } else {
                d->editor=new Editor();d->view=d->editor;bool binary=loaded->data.binary || !loaded->data.utf8;d->bom=loaded->data.bom;
                if(binary) {
                    d->editor->SetText(HexPreview(loaded->data.bytes,d->stamp.size),true);
                    if(!loaded->data.utf8 && !loaded->data.binary) d->name+=" · non-UTF-8";
                } else d->editor->Adopt(*loader,loaded->data.eol);
                d->editor->State()->config=std::move(loaded->config);d->editor->SetLanguage(binary?"preview.txt":path,!binary && d->stamp.size>8*1024*1024);d->editor->ApplySettings(fEditorSettings);
            }
            auto* original=ByID(originalID);
            bool front=activate && focus==fFocusSerial && (!original || !original->editor || original->editor->InputRevision()==originalRevision);
            // An explicit file open may finish in the background; a stale
            // preview must never replace a newer choice or take input focus.
            if(preview && !front) { delete d->view;finish();return; }
            auto* document=d.get();fDocuments.push_back(std::move(d));
            ShowDocument(*pane,*document,line,column,preview,front,focusEditor,true);
            if(activate) RememberRecent(path,false);
            // The saved session's view state applies once, to the open that
            // restores it; an explicit location (a search hit) wins over it.
            auto restored=fRestoreDocuments.find(path);
            if(restored!=fRestoreDocuments.end()) {
                if(!line) for(auto& tab:pane->tabs) if(tab->document==document->id) RestoreView(*tab,restored->second);
                fRestoreDocuments.erase(restored);
            }
            finish();
        };
    },{},[this,path,preview](const std::string& error) {
        fPendingOpen.erase(path);fPendingRequests.erase(path);Notice("Open failed: "+error);FinishRestore();
    });
}
void Workspace::Save(Document* d,bool saveAs) {
    if(!d || !d->editor || d->saving || d->editor->SendMessage(SCI_GETREADONLY)) return;
    for(auto& pane:fPanes) for(auto& tab:pane->tabs) if(tab->document==d->id) tab->preview=false;
    UpdateTabs();
    if(saveAs || d->path.empty()) {
        if(fSavePanel && fSavePanel->IsShowing()) { fSavePanel->Window()->Activate();return; }
        fSavePanelID=d->id;fSavePanelAccepted=false;BMessage message(kSaveChosen);
        message.AddInt64("panel_token",++fSavePanelToken);message.AddInt64("document_id",d->id);
        BMessenger target(this);fSavePanel=std::make_unique<BFilePanel>(B_SAVE_PANEL,&target,nullptr,B_FILE_NODE,false,&message);
        if(!fProject.empty()) fSavePanel->SetPanelDirectory(fProject.c_str());fSavePanel->SetSaveText(d->name.c_str());fSavePanel->Show();return;
    }
    SaveTo(d->id,d->path);
}
void Workspace::SaveTo(int64 id,const std::string& input) {
    if(fApplyingEdit || EditPathBusy(input)) { Notice("Wait for the project edit to finish before saving.");return; }
    auto* d=ByID(id);if(!d || !d->editor || d->saving) return;
    std::string path=CanonicalPath(input);FileStamp expected=d->path==path?d->stamp:StatFile(path);
    for(const auto& other:fDocuments) if(other->id!=id && other->path==path) {
        d->closeAfterSave=false;CancelQuit();fSaveQueue.clear();fCloseQueue.clear();fClosingPane=0;
        Notice("That file is already open in another tab. Close that tab or choose another name.");return;
    }
    // Save As replacement was confirmed by the native BFilePanel.
    auto text=std::make_shared<std::string>(d->editor->Text());if(d->bom) text->insert(0,"\xef\xbb\xbf");
    int64 revision=d->editor->Revision();d->saving=true;UpdateStatus();
    fJobs->Submit([this,id,path,expected,text,revision](const auto& cancel) {
        auto error=SaveFile(path,*text,expected);auto stamp=StatFile(path);
        auto config=error.empty()?ReadDocumentConfig(path,&cancel):DocumentConfig{};
        return [this,id,path,error,stamp,revision,text,config=std::move(config)] {
            auto* document=ByID(id);if(!document) return;
            document->saving=false;
            if(!error.empty()) {
                document->closeAfterSave=false;CancelQuit();fSaveQueue.clear();fCloseQueue.clear();fClosingPane=0;Notice(error);(new BAlert("Save File",error.c_str(),"OK"))->Go();return;
            }
            bool renamed=document->path!=path;if(renamed) CloseLanguage(*document);
            document->path=path;document->name=fs::path(path).filename().string();document->stamp=stamp;document->external=false;
            fJobs->Cancel("document-config-"+std::to_string(id));++document->configSerial;document->configPending=false;document->editor->State()->config=config;
            RememberRecent(path,false);
            std::string_view saved(*text);if(document->bom) saved.remove_prefix(3);
            if(document->editor->Matches(saved)) { document->editor->MarkSaved();ClearRecovery(*document); }
            for(auto& pane:fPanes) for(auto& tab:pane->tabs) if(tab->document==id && tab->editor) tab->editor->SetLanguage(path,stamp.size>8*1024*1024);UpdateTabs();SaveSettings();
            if(auto* server=EnsureLanguage(*document);server && server->Ready()) { SyncLanguage(*document,*server);server->Save(document->serverURI,std::string(saved)); }
            if(document->closeAfterSave) {
                document->closeAfterSave=false;
                CloseView(document->closeView);
            }
            fGit->Refresh();
            // Saving in place keeps the project's file list; a new name may add a file.
            if(renamed) RefreshIndex();
            if(fQuitWhenSaved) PostMessage(B_QUIT_REQUESTED);
            ContinueSaveAll();
            ContinueCloseTabs();
        };
    },{},[this,id](const std::string& error) {
        if(auto* document=ByID(id)) { document->saving=false;document->closeAfterSave=false; }
        CancelQuit();fSaveQueue.clear();fCloseQueue.clear();fClosingPane=0;Notice("Save failed: "+error);
    });
}
void Workspace::ContinueSaveAll() {
    while(!fSaveQueue.empty()) {
        auto* document=ByID(fSaveQueue.front());
        if(document && document->saving) return;
        if(document && document->editor && document->editor->Dirty()) { Save(document);return; }
        fSaveQueue.pop_front();
    }
}
void Workspace::CancelQuit() {
    if(fQuitWhenSaved) { BMessage message(kWorkspaceQuitCancelled);message.AddMessenger("workspace",BMessenger(this));be_app->PostMessage(&message); }
    fQuitWhenSaved=false;fQuitDiscarded.clear();
}
bool Workspace::QuitRequested() {
    if(fApplyingEdit) { fCancelEdit=true;Notice("Cancelling the remaining project edits. Close again when the current file finishes.");return false; }
    for(const auto& d:fDocuments) if(!d->path.empty() && EditPathBusy(d->path)) { Notice("A project edit is using this window. Wait for it to finish before closing.");return false; }
    if(!fQuitWhenSaved) fQuitDiscarded.clear();
    fQuitWhenSaved=true;
    for(auto& d:fDocuments) {
        if(d->saving) { fQuitWhenSaved=true;return false; }
        if(!d->editor || !d->editor->Dirty()) continue;
        auto discarded=fQuitDiscarded.find(d->id);
        if(discarded!=fQuitDiscarded.end() && discarded->second==d->editor->Revision()) continue;
        int32 choice=(new BAlert("Unsaved Changes",("Save changes to "+d->name+" before quitting?").c_str(),"Cancel","Discard","Save",B_WIDTH_AS_USUAL,B_WARNING_ALERT))->Go();
        if(choice==0) { CancelQuit();return false; }
        if(choice==2) { fQuitWhenSaved=true;Save(d.get());return false; }
        fQuitDiscarded[d->id]=d->editor->Revision();
    }
    if(fHistoryPending) SaveSearchHistory(true); // a change still waiting for the lane
    fRecoveryTimer.reset();fSnapshot.reset();fRecoveryJobs.reset();
    for(const auto& d:fDocuments) if(!d->recoveryFile.empty()) fRetiredDrafts.insert(d->recoveryFile);
    for(const auto& file:fRetiredDrafts) unlink(file.c_str());
    SaveSettings();
    // A deliberately closed detached window must not reappear at next launch.
    // Its private session is retained on abnormal exit for recovery instead.
    if(fSessionDirectory!=fSettings) {
        unlink((fSessionDirectory+"/settings").c_str());rmdir(fRecoveryDirectory.c_str());rmdir(fSessionDirectory.c_str());
    }
    return true;
}
void Workspace::ApplyTheme(int index) {
    if(index>=0) fEditorSettings.SetTheme(BuiltinColorThemes()[std::clamp(index,0,int(BuiltinColorThemes().size())-1)]);fEditorSettings.Normalize();const auto& theme=fEditorSettings.Colors();
    for(int32 i=0;i<CountChildren();++i) ThemeView(ChildAt(i),theme);
    auto* filesTitle=static_cast<BStringView*>(FindView("files title"));
    BSize titleSize(filesTitle->StringWidth(filesTitle->Text())+2,B_SIZE_UNSET);
    filesTitle->SetExplicitMinSize(titleSize);filesTitle->SetExplicitMaxSize(titleSize);
    fExplorer->ApplyTheme(theme);fRefresh->ApplyTheme(theme);fTerminal->ApplyTheme(theme);fGit->ApplySettings(fEditorSettings);fSymbolBar->ApplyTheme(theme);
    fProblems->ApplyTheme(theme);
    for(auto& pane:fPanes) {
        pane->strip->ApplyTheme(theme);
        for(auto& tab:pane->tabs) {
            if(tab->editor) tab->editor->ApplySettings(fEditorSettings);
            if(auto* preview=dynamic_cast<PreviewView*>(tab->view)) preview->ApplyTheme(theme);
            if(auto* markdown=dynamic_cast<MarkdownPane*>(tab->view)) markdown->ApplySettings(fEditorSettings);
        }
    }
    PopulateThemeMenu(fThemes,kTheme,fEditorSettings.theme,fSettings,fEditorSettings.themeID);fThemes->SetTargetForItems(this);
    BMessage appearance(kWindowTheme);fEditorSettings.WriteTo(appearance);
    for(auto& search:fSearchWindows) if(search.IsValid()) search.SendMessage(&appearance);
    for(auto target:{fEditWindow,fRenameWindow,fLanguageToolsWindow}) if(target.IsValid()) target.SendMessage(&appearance);
    for(auto& d:fDocuments) {if(d->externalWindow.IsValid()) d->externalWindow.SendMessage(&appearance);if(d->settingsWindow.IsValid()) d->settingsWindow.SendMessage(&appearance);}
    if(auto* bar=dynamic_cast<BMenuBar*>(FindView("menu"))) if(auto* item=bar->FindItem(kToggleMinimap)) item->SetMarked(fEditorSettings.minimap);
    if(fPreferencesWindow.IsValid()) { BMessage settings(kSyncPreferences);fEditorSettings.WriteTo(settings);fPreferencesWindow.SendMessage(&settings); }
    SaveSettings();
    be_app->PostMessage(kRecentsChanged);
}
void Workspace::ShowPreferences() {
    if(fPreferencesWindow.IsValid()) { fPreferencesWindow.SendMessage(kShowPreferences);return; }
    auto* window=new PreferencesWindow(BMessenger(this),fEditorSettings,Frame(),fSettings);
    fPreferencesWindow=BMessenger(window);window->Show();
}
void Workspace::ShowFind(bool hide) {
    if(fMobile) { ShowMobileFind(!hide);return; }
    auto* tab=CurrentTab();auto* editor=tab?tab->editor:nullptr;
    bool findFocused=fFindText->TextView()->IsFocus();
    // Find / Replace hides the bar only from the bar itself (or its ×); from
    // the editor it (re)starts a search, so a selection can seed an open bar.
    if(!fFindBar->IsHidden() && (hide || findFocused || !editor)) { fFindBar->Hide();for(auto& d:fDocuments) if(d->editor) d->editor->ClearSearchHighlights();if(Current() && Current()->editor) Current()->editor->MakeFocus();return; }
    // Seed the query with a single-line selection; otherwise keep the last
    // query. With In Selection on, the selection is the scope, not the query.
    if(editor && !fInSelection->Value()) {
        auto start=editor->SendMessage(SCI_GETSELECTIONSTART),end=editor->SendMessage(SCI_GETSELECTIONEND);
        if(end>start && end-start<=1024 && editor->SendMessage(SCI_LINEFROMPOSITION,start)==editor->SendMessage(SCI_LINEFROMPOSITION,end)) {
            std::string text(end-start,'\0');Sci_TextRangeFull range{{Sci_Position(start),Sci_Position(end)},text.data()};
            text.push_back('\0');range.lpstrText=text.data();editor->SendMessage(SCI_GETTEXTRANGEFULL,0,reinterpret_cast<sptr_t>(&range));text.resize(end-start);
            fFindText->SetText((fRegex->Value()?QuoteRegex(text):text).c_str());
        }
    }
    if(fFindBar->IsHidden()) fFindBar->Show(); // Show and Hide nest on Haiku
    RunFind(kFindChanged);fFindText->MakeFocus();fFindText->TextView()->SelectAll();
}
void Workspace::Search(bool search) {
    if(fProject.empty()) { Notice("Open a project folder first.");return; }
    auto* window=new SearchWindow(this,fProject,fIndexSlot,search,fEditorSettings.Colors(),fPreviewTabs);fSearchWindows.emplace_back(window);
}
void Workspace::PromptLine() { new PromptWindow(this,"Go to Line","Line or line:column",kGoToResult,fEditorSettings.Colors()); }
void Workspace::CopyPermalink() {
    auto* d=Current();
    if(!d || !d->editor || d->path.empty() || fGitRoot.empty()) { Notice("Open a saved file in a Git project first.");return; }
    if(d->editor->SendMessage(SCI_GETREADONLY)) { Notice("Permalinks are available for source text, not binary previews.");return; }
    if(d->editor->Dirty() || d->external) { Notice("Save or reload this file before copying a permalink.");return; }
    std::error_code error;auto relative=fs::relative(d->path,fGitRoot,error).string();
    if(error || relative.rfind("../",0)==0) { Notice("This file is outside the project repository.");return; }
    auto start=d->editor->SendMessage(SCI_GETSELECTIONSTART),end=d->editor->SendMessage(SCI_GETSELECTIONEND);
    size_t first=d->editor->SendMessage(SCI_LINEFROMPOSITION,start)+1,last=d->editor->SendMessage(SCI_LINEFROMPOSITION,end>start?end-1:end)+1;
    auto root=fGitRoot;Notice("Creating GitHub permalink…");
    fJobs->Submit([this,relative,root,first,last](const auto& cancel) {
        auto result=GitRepository(root).Permalink(relative,first,last,&cancel);
        return [this,result=std::move(result)] {
            if(!result.ok()) { Notice(result.diagnostic());return; }
            if(be_clipboard->Lock()) {
                be_clipboard->Clear();be_clipboard->Data()->AddData("text/plain",B_MIME_TYPE,result.output.data(),result.output.size());be_clipboard->Commit();be_clipboard->Unlock();Notice("Copied "+result.output);
            }
        };
    });
}

void Workspace::RememberRecent(const std::string& path,bool folder) {
    // Canonicalizing and syncing the recents file can block on storage: use
    // the ordered recovery lane, not the window thread.
    auto remember=[settings=fSettings,path,folder] { if(RecentItems(settings).Remember(path,folder)) be_app->PostMessage(kRecentsChanged); };
    if(!fRecoveryJobs) { remember();return; }
    fRecoveryJobs->Submit([remember](const auto&) { remember();return AsyncQueue::Callback{}; });
}
void Workspace::RestoreSettings(bool restoreSession) {
    BFile file((fSessionDirectory+"/settings").c_str(),B_READ_ONLY);BMessage settings;
    bool hasSession=file.InitCheck()==B_OK;
    if(file.InitCheck()!=B_OK && fSessionDirectory!=fSettings) file.SetTo((fSettings+"/settings").c_str(),B_READ_ONLY);
    settings.Unflatten(&file);fRestoring=true;
    fEditorSettings.ReadFrom(settings,fSettings);bool previewTabs=true;if(settings.FindBool("preview_tabs",&previewTabs)==B_OK) fPreviewTabs=previewTabs;
    BRect frame;if(settings.FindRect("frame",&frame)==B_OK && frame.Width()>600 && frame.Height()>400) { MoveTo(frame.LeftTop());ResizeTo(frame.Width(),frame.Height()); }
    if(restoreSession && hasSession) {
        settings.FindMessage("editor_layout",&fRestoreLayout);
        const char* project=nullptr;if(settings.FindString("project",&project)==B_OK && project && *project) OpenProject(project);
        const char* path=nullptr;
        for(int32 i=0;settings.FindString("file",i,&path)==B_OK;++i) fRestorePaths.push_back(path);
        BMessage state;
        for(int32 i=0;settings.FindMessage("document",i,&state)==B_OK;++i)
            if(state.FindString("path",&path)==B_OK) fRestoreDocuments[path]=state;
        if(settings.FindString("selected",&path)==B_OK) fRestoreSelected=path;
    }
    auto drafts=ListDrafts(fRecoveryDirectory);fRestoringDrafts=drafts.size();
    for(const auto& draft:drafts) RestoreDraft(draft);
    FinishRestore();
}
void Workspace::SaveSettings() {
    if(fRestoring) return;
    BMessage settings;fEditorSettings.WriteTo(settings);settings.AddRect("frame",fMobile?fDesktopFrame:Frame());settings.AddString("project",fProject.c_str());
    settings.AddBool("preview_tabs",fPreviewTabs);auto layout=LayoutState(*fLayout);settings.AddMessage("editor_layout",&layout);
    if(auto* d=Current()) settings.AddString("selected",d->path.empty()?d->recoveryFile.c_str():d->path.c_str());
    for(const auto& d:fDocuments) if(!d->path.empty()) {
        settings.AddString("file",d->path.c_str());BMessage state;state.AddString("path",d->path.c_str());
        if(d->editor) {
            state.AddInt64("caret",d->editor->SendMessage(SCI_GETCURRENTPOS));state.AddInt64("anchor",d->editor->SendMessage(SCI_GETANCHOR));
            state.AddInt64("first",d->editor->SendMessage(SCI_GETFIRSTVISIBLELINE));state.AddInt32("zoom",d->editor->SendMessage(SCI_GETZOOM));state.AddInt32("wrap",d->editor->SendMessage(SCI_GETWRAPMODE));
        }
        settings.AddMessage("document",&state);
    }
    BFile file((fSessionDirectory+"/settings.tmp").c_str(),B_WRITE_ONLY|B_CREATE_FILE|B_ERASE_FILE);
    if(file.InitCheck()==B_OK && settings.Flatten(&file)==B_OK) { file.Sync();rename((fSessionDirectory+"/settings.tmp").c_str(),(fSessionDirectory+"/settings").c_str()); }
}
void Workspace::FinishRestore() {
    if(!fRestoring || fRestoringDrafts) return;
    if(!fRestoreFilesStarted) {
        fRestoreFilesStarted=true;
        for(const auto& path:fRestorePaths) {
            bool open=false;for(const auto& document:fDocuments) if(document->path==path) open=true;
            if(!open) OpenFile(path,0,0,false); // a missing file fails on the worker, without an alert
        }
    }
    if(!fPendingOpen.empty() || fResolvingOpens) return;
    fRestoring=false;fRestoreDocuments.clear(); // startup state is for startup only
    if(!fFocusSerial && !fRestoreLayout.IsEmpty()) RestoreLayout();
    else if(!fFocusSerial && !fDocuments.empty()) {
        size_t selected=0;for(size_t i=0;i<fDocuments.size();++i) if(fDocuments[i]->path==fRestoreSelected || fDocuments[i]->recoveryFile==fRestoreSelected) { selected=i;break; }
        SelectTab(selected);
    }
    SaveSettings();
}
void Workspace::RestoreDraft(const std::string& file) {
    auto loader=fLoaderFactory->CreateLoader(StatFile(file).size>8*1024*1024);
    fJobs->Submit([this,file,loader](const auto& cancel) {
        Draft draft;
        if(!loader->loader) draft.error="Not enough memory to recover this document.";
        else draft=ReadDraft(file,[&](auto chunk){return !cancel && loader->loader->AddData(chunk.data(),chunk.size())==SC_STATUS_OK;});
        auto config=draft.ok()?ReadDocumentConfig(draft.path,&cancel):DocumentConfig{};
        auto disk=draft.ok() && !draft.path.empty()?StatFile(draft.path):FileStamp{};
        return [this,file,loader,draft=std::move(draft),config=std::move(config),disk] {
            --fRestoringDrafts;
            if(!draft.ok()) { (new BAlert("Document Recovery",(file+"\n\n"+draft.error).c_str(),"OK"))->Go();FinishRestore();return; }
            auto d=std::make_unique<Document>();d->id=fNextID++;d->path=draft.path;d->name=draft.name;d->stamp=draft.base;d->bom=draft.bom;
            d->recoveryFile=file;d->external=!d->path.empty() && disk!=d->stamp;
            d->editor=new Editor();d->view=d->editor;d->editor->Adopt(*loader,draft.eol);d->editor->MarkRecovered();
            d->editor->State()->config=config;
            d->editor->SetLanguage(d->path,d->editor->SendMessage(SCI_GETLENGTH)>8*1024*1024);d->editor->ApplySettings(fEditorSettings);
            d->recoveryRevision=d->editor->Revision();d->lastRecovery=system_time();
            AddTab(*fActivePane,*d,false,true);fDocuments.push_back(std::move(d));
            fDocuments.back()->editor->SendMessage(SCI_SETSEL,draft.anchor,draft.caret);fDocuments.back()->editor->SendMessage(SCI_SETFIRSTVISIBLELINE,draft.firstLine);
            FinishRestore();Notice("Recovered unsaved changes. Save the document to keep them in its source file.");
        };
    },{},[this](const std::string& error){--fRestoringDrafts;Notice("Recovery failed: "+error);FinishRestore();});
}
void Workspace::StartRecovery() {
    if(fSnapshot || !fRecoveryJobs || fRestoring) return;
    for(auto& d:fDocuments) {
        // A read-only preview (a binary file's hex dump) has no text to recover.
        if(!d->editor || !d->editor->Dirty() || d->editor->SendMessage(SCI_GETREADONLY) || d->saving || d->recovering || d->recoveryRevision==d->editor->Revision() || system_time()-d->lastRecovery<10000000) continue;
        if(d->recoveryFile.empty()) d->recoveryFile=fRecoveryDirectory+"/"+fSessionToken+"-"+std::to_string(d->id)+".draft";
        auto draft=std::make_shared<Draft>();draft->path=d->path;draft->name=d->name;draft->base=d->stamp;draft->bom=d->bom;draft->eol=d->editor->SendMessage(SCI_GETEOLMODE);
        draft->caret=d->editor->SendMessage(SCI_GETCURRENTPOS);draft->anchor=d->editor->SendMessage(SCI_GETANCHOR);draft->firstLine=d->editor->SendMessage(SCI_GETFIRSTVISIBLELINE);
        fSnapshot=std::make_unique<Snapshot>(Snapshot{d->id,d->editor->Revision(),size_t(d->editor->SendMessage(SCI_GETLENGTH)),0,draft});
        d->lastRecovery=system_time();
        BMessage tick(kRecoveryTick);fRecoveryTimer=std::make_unique<BMessageRunner>(BMessenger(this),&tick,16000);return;
    }
}
void Workspace::RecoveryTick() {
    if(!fSnapshot) { fRecoveryTimer.reset();return; }
    auto* d=ByID(fSnapshot->id);
    if(!d || d->saving || !d->editor->Dirty() || d->editor->Revision()!=fSnapshot->revision) { fSnapshot.reset();fRecoveryTimer.reset();return; }
    try {
        auto& s=*fSnapshot;auto count=std::min<size_t>(2*1024*1024,s.total-s.offset);
        if(s.offset==0) s.draft->text.reserve(s.total+1);
        s.draft->text.resize(s.offset+count+1);
        Sci_TextRangeFull range{{Sci_Position(s.offset),Sci_Position(s.offset+count)},s.draft->text.data()+s.offset};
        d->editor->SendMessage(SCI_GETTEXTRANGEFULL,0,reinterpret_cast<sptr_t>(&range));s.offset+=count;s.draft->text.resize(s.offset);
        if(s.offset<s.total) return;
        auto draft=s.draft;auto file=d->recoveryFile;auto revision=s.revision,id=s.id;d->recovering=true;
        fRecoveryJobs->Submit([this,draft,file,id,revision](const auto& cancel) {
            auto error=cancel?std::string("Recovery cancelled."):WriteDraft(file,*draft);
            return [this,id,revision,error] {
                if(auto* d=ByID(id)) { d->recovering=false;if(error.empty()) d->recoveryRevision=revision;else Notice("Recovery snapshot failed: "+error); }
            };
        },file,[this,id](const std::string& error){if(auto* d=ByID(id)) d->recovering=false;Notice("Recovery snapshot failed: "+error);});
        fSnapshot.reset();fRecoveryTimer.reset();SaveSettings();
    } catch(const std::exception& error) { fSnapshot.reset();fRecoveryTimer.reset();Notice("Recovery snapshot failed: "+std::string(error.what())); }
}
void Workspace::ClearRecovery(Document& d) {
    if(fSnapshot && fSnapshot->id==d.id) { fSnapshot.reset();fRecoveryTimer.reset(); }
    if(d.recoveryFile.empty() || !fRecoveryJobs) return;
    auto file=d.recoveryFile;fRetiredDrafts.insert(file);fRecoveryJobs->Cancel(file);
    fRecoveryJobs->Submit([file](const auto&) { unlink(file.c_str());return AsyncQueue::Callback{}; });
    d.recovering=false;d.recoveryRevision=-1;
}
void Workspace::Pulse() {
    StartRecovery();CheckExternalFiles();PollProject();
    RefreshDocumentConfigs();
}
void Workspace::MessageReceived(BMessage* message) {
    if(MobileMessage(message)) return;
    if(message->what==B_NODE_MONITOR) {
        int32 opcode=0,fields=0;message->FindInt32("opcode",&opcode);message->FindInt32("fields",&fields);
        if(opcode==B_STAT_CHANGED && !(fields&(B_STAT_SIZE|B_STAT_MODIFICATION_TIME|B_STAT_CHANGE_TIME|B_STAT_MODE))) return;
        int32 device=0;message->FindInt32("device",&device);
        for(auto name:{"directory","from directory","to directory"}) { int64 node=0;if(message->FindInt64(name,&node)==B_OK) { auto found=fWatchedNodes.find({uint64_t(device),uint64_t(node)});if(found!=fWatchedNodes.end()) fMonitorPriority.push_back(found->second); } }
        BMessage tick(kExternalTick);fExternalTimer=std::make_unique<BMessageRunner>(BMessenger(this),&tick,250000,1);return;
    }
    if(message->what==kExternalTick) { fExternalTimer.reset();Pulse();RefreshSearchWindows();return; }
    if(message->what==kExternalCompare || message->what==kExternalReload || message->what==kExternalKeep || message->what==kExternalBackups) { ResolveExternal(*message);return; }
    if(message->what==kTabDragUpdate || message->what==kTabDragEnd || message->what==kTabDragCancel) { TrackTabDrag(*message);return; }
    if(message->what==kDetachTabReady) {
        auto id=fDetachTab;auto point=fDetachPoint;fDetachTimer.reset();fDetachTab=0;
        if(id) DetachTab(id,point);return;
    }
    // BMenuItem appends its menu position as "index". These menu commands
    // operate on the current tab; that position is not a document/session index.
    bool currentTab=false;
    if(message->FindBool("current_tab",&currentTab)==B_OK && currentTab) message->RemoveName("index");
    SyncFocus();
    int64 paneID=0;if(message->FindInt64("pane",&paneID)==B_OK) {
        auto* pane=FindPane(paneID);if(!pane) return;ActivatePane(pane);
    }
    auto* d=Current();auto* editor=d?d->editor:nullptr;
    auto tabIndex=[&] {
        int64 id;
        if(message->FindInt64("tab_id",&id)==B_OK) {
            for(size_t i=0;i<fActivePane->tabs.size();++i) if(fActivePane->tabs[i]->id==id) return static_cast<int>(i);
            return -1;
        }
        int32 index;
        return message->FindInt32("index",&index)==B_OK?static_cast<int>(index):fActivePane->selected;
    };
    switch(message->what) {
        case kMarkdownPreview:if(auto* tab=CurrentTab();tab && tab->editor) {SetMarkdownPreview(*tab,!dynamic_cast<MarkdownPane*>(tab->view));UpdateTabs();SaveSettings();}break;
        case kMarkdownFocus:if(auto* tab=CurrentTab();tab && tab->editor) {SetMarkdownPreview(*tab,true);static_cast<MarkdownPane*>(tab->view)->Preview()->MakeFocus();UpdateTabs();SaveSettings();}break;
        case kMarkdownLink:OpenMarkdownLink(*message);break;
        case kLanguageTick:LanguageTick();break;
        case kShowLanguageTools:ShowLanguageTools();break;
        case kApplyLanguageTools: {
            auto error=fLanguageTools.Load(fSettings);
            if(error.empty()) { ResetLanguages();UpdateSymbolBar(); }else Notice(error);
            break;
        }
        case kFormatPrettier:case kComplete:case kCompletionChosen: {
            void* source=nullptr;if(message->FindPointer("editor",&source)!=B_OK) source=editor;
            Editor* target=ByEditor(source)?static_cast<Editor*>(source):nullptr;
            if(message->what==kFormatPrettier) FormatDocument(target);
            else if(message->what==kComplete) Complete(target);
            else { const char* label;if(message->FindString("label",&label)==B_OK) AcceptCompletion(target,label); }
            break;
        }
        case kCancelCompletion:CancelCompletion();break;
        case kEditorText:case kEditorTyped: {
            void* source=nullptr;message->FindPointer("editor",&source);
            if(auto* document=ByEditor(source)) {
                if(message->what==kEditorText) {
                    if(document->analysisRevision!=document->editor->InputRevision()) InvalidateAnalysis(*document);
                    UpdateTabs();
                    if(!fFindBar->IsHidden()) { BMessage refresh(kFindRefresh);fFindTimer=std::make_unique<BMessageRunner>(BMessenger(this),&refresh,150000,1); }
                    if(fCompletionDocument==document->id) CancelCompletion();
                    document->languageDirty=true;document->textChangedAt=system_time();
                    if(document==Current()) UpdateSymbolBar();
                } else if(document==Current() && fLanguageTools.completion) {
                    int32 character=0;message->FindInt32("character",&character);
                    fTypedDocument=document->id;fTypedAt=system_time();fTypedCharacter=character;
                }
            }
            break;
        }
        case kEditorFocus:SyncFocus();if(!fFindBar->IsHidden()) RunFind(kFindChanged);break;
        case kBrowseSymbols:fModeLayout->SetVisibleItem(int32(0));fSymbolBar->Browse();break;
        case kSymbolChosen: {
            int64 document=0,version=0;int32 symbol=-1;
            message->FindInt64("document",&document);message->FindInt64("version",&version);message->FindInt32("symbol",&symbol);
            auto* selected=ByID(document);
            if(selected && selected==d && selected->editor && selected->symbolVersion==version && !selected->languageDirty
                    && symbol>=0 && symbol<static_cast<int32>(selected->symbols.size()) && selected->editor->Matches(selected->serverText)) {
                auto offset=selected->symbols[symbol].selection;CancelCompletion();RecordJump();
                ++fFocusSerial;fModeLayout->SetVisibleItem(int32(0));
                auto line=editor->SendMessage(SCI_LINEFROMPOSITION,offset);editor->SendMessage(SCI_ENSUREVISIBLEENFORCEPOLICY,line);
                editor->SendMessage(SCI_GOTOPOS,offset);editor->SendMessage(SCI_SCROLLCARET);editor->MakeFocus();
            }
            break;
        }
        case kQuitApplication:be_app->PostMessage(B_QUIT_REQUESTED);break;
        case kShowLauncher:be_app->PostMessage(kShowLauncher);break;
        case kActivateWorkspace:Activate();break;
        case kWorkDone:DrainJobs();break;
        case kRecoveryTick:RecoveryTick();break;
        case kPulse:Pulse();break;
        case kOpenProject: {
            const char* path;if(message->FindString("path",&path)==B_OK) { OpenProject(path);break; }
            BMessage selected(kProjectChosen);BMessenger target(this);
            fFolderPanel=std::make_unique<BFilePanel>(B_OPEN_PANEL,&target,nullptr,B_DIRECTORY_NODE,false,&selected);fFolderPanel->Show();break;
        }
        case kProjectChosen:case kFileChosen: {
            entry_ref ref;
            for(int32 i=0;message->FindRef("refs",i,&ref)==B_OK;++i) { BPath path(&ref);if(message->what==kProjectChosen) OpenProject(path.Path());else OpenFile(path.Path()); }
            break;
        }
        case kOpenFile: {
            const char* searchProject=nullptr;if(message->FindString("search_project",&searchProject)==B_OK && fProject!=searchProject) break;
            const char* path;
            if(message->FindString("path",&path)==B_OK) {
                int64 line=0,column=0;message->FindInt64("line",&line);message->FindInt64("column",&column);bool preview=false;message->FindBool("preview",&preview);
                if(preview && !fPreviewTabs) break;
                OpenFile(path,line,column,true,preview,0,!preview);break;
            }
            int32 index;
            if(!message->HasBool("file_picker") && message->FindInt32("index",&index)==B_OK) {
                auto* item=static_cast<FileItem*>(fExplorer->ItemAt(index));if(item && !item->placeholder && !item->entry.directory) OpenFile(item->entry.path);break;
            }
            BMessage selected(kFileChosen);BMessenger target(this);
            fOpenPanel=std::make_unique<BFilePanel>(B_OPEN_PANEL,&target,nullptr,B_FILE_NODE,true,&selected);
            if(!fProject.empty()) fOpenPanel->SetPanelDirectory(fProject.c_str());fOpenPanel->Show();break;
        }
        case kNewFile:NewFile();break;
        case kKeepTab:KeepTab(tabIndex());break;
        case kReopenTab:ReopenTab();break;
        case kSplitRight:case kSplitDown:
            if(message->HasInt64("tab_id")) SelectTab(tabIndex());
            SplitPane(message->what==kSplitRight?B_HORIZONTAL:B_VERTICAL);break;
        case kNextPane:CyclePane(1);break;
        case kPreviousPane:CyclePane(-1);break;
        case kClosePane:fClosingPane=fActivePane->id;CloseTabs();break;
        case kPreviewTabs:
            fPreviewTabs=!fPreviewTabs;
            if(!fPreviewTabs) for(auto& pane:fPanes) for(auto& tab:pane->tabs) tab->preview=false;
            if(auto* menu=dynamic_cast<BMenuBar*>(FindView("menu"))) if(auto* item=menu->FindItem(kPreviewTabs)) item->SetMarked(fPreviewTabs);
            UpdateTabs();SaveSettings();break;
        case kSave:Save(d);break;
        case kSaveAs:Save(d,true);break;
        case kSaveAll:
            fSaveQueue.clear();for(auto& document:fDocuments) if(document->editor && document->editor->Dirty()) fSaveQueue.push_back(document->id);
            ContinueSaveAll();break;
        case kSaveChosen: {
            entry_ref directory;const char* name;
            int64 token=0,id=0;message->FindInt64("panel_token",&token);message->FindInt64("document_id",&id);
            if(token!=fSavePanelToken || fSavePanelAccepted) break;
            if(message->FindRef("directory",&directory)==B_OK && message->FindString("name",&name)==B_OK) {
                fSavePanelAccepted=true;
                if(fSavePanel) fSavePanel->Hide();
                BPath path(&directory);path.Append(name);SaveTo(id,path.Path());
            }
            break;
        }
        case B_CANCEL: {
            // BFilePanel also sends B_CANCEL when it hides after an accepted save.
            int64 token=0;if(message->FindInt64("panel_token",&token)!=B_OK || token!=fSavePanelToken || fSavePanelAccepted) break;
            CancelQuit();fSaveQueue.clear();fCloseQueue.clear();fClosingPane=0;if(auto* document=ByID(fSavePanelID)) document->closeAfterSave=false;break;
        }
        case kCloseTab: {
            if(!message->HasInt64("tab_id") && !message->HasInt32("index") && fTerminal->OwnsFocus()) {
                fTerminal->CloseTerminal(fTerminal->IndexForMessage(*message));FinishTerminalClose();
            } else CloseTab(tabIndex());
            break;
        }
        case kSelectTab:SelectTab(tabIndex());break;
        case kCloseAllTabs:CloseTabs();break;
        case kCloseOtherTabs:if(auto index=tabIndex();index>=0) CloseTabs(index);break;
        case kEditorChanged:case kEditorPosition: {
            void* source=nullptr;message->FindPointer("editor",&source);
            if(message->what==kEditorChanged) {
                if(auto* document=ByEditor(source)) {
                    ++document->revision;
                    // Undo back to the saved text: the last draft (or one being
                    // written) no longer holds unsaved work, so retire it.
                    if(document->editor && !document->editor->Dirty() && !document->saving
                        && (document->recoveryRevision!=-1 || document->recovering || (fSnapshot && fSnapshot->id==document->id))) ClearRecovery(*document);
                }
                UpdateTabs();
            } else if(editor==source) {
                UpdateStatus();if(editor) fSymbolBar->SetPosition(editor->SendMessage(SCI_GETCURRENTPOS));
                if(editor && fCompletionDocument==d->id && editor->SendMessage(SCI_GETCURRENTPOS)!=fCompletionCaret) CancelCompletion();
            }
            break;
        }
        case B_UNDO:case B_REDO:case B_CUT:case B_COPY:case B_PASTE:case B_SELECT_ALL: {
            auto* focus=CurrentFocus();
            bool inEditor=false;for(BView* v=focus;v;v=v->Parent()) if(v==editor) inEditor=true;
            if(editor && inEditor) {
                if(message->what==B_UNDO && d && EditPathBusy(d->path)) { Notice("Wait for the project edit to finish before Undo.");break; }
                if(message->what==B_UNDO && fLastEdit && fLastEdit->rename && !fApplyingEdit) {
                    bool renameUndo=false;for(const auto& file:fLastEdit->files) if(file.applied && !file.restored && file.before.path==d->path && editor->Matches(file.after)) renameUndo=true;
                    if(renameUndo) { ++fEditSerial;if(fEditWindow.IsValid()) fEditWindow.SendMessage(B_QUIT_REQUESTED);fEditWindow=BMessenger();fEditPlan=fLastEdit;fRestoringEdit=true;ApplyProjectEdit(true);break; }
                }
                uint32 command=message->what==B_UNDO?SCI_UNDO:message->what==B_REDO?SCI_REDO:message->what==B_CUT?SCI_CUT:message->what==B_COPY?SCI_COPY:message->what==B_PASTE?SCI_PASTE:SCI_SELECTALL;
                editor->SendMessage(command);
            } else if(focus) focus->MessageReceived(message);
            break;
        }
        case kNavigateBack:Navigate(-1);break;
        case kNavigateForward:Navigate(1);break;
        case kRevealFile:
            if(message->HasInt64("tab_id")) SelectTab(tabIndex());
            RevealActiveFile();break;
        case kPasteVerbatim:
            // Like Paste, but keeps leading whitespace as copied (Makefile
            // recipes, Python, Markdown code). Native paste for multiple or
            // rectangular selections never reindents either.
            if(editor && !editor->SendMessage(SCI_GETREADONLY)) { if(!editor->PasteClipboard(false)) editor->SendMessage(SCI_PASTE);editor->MakeFocus(); }
            break;
        case kShowPreferences:ShowPreferences();break;
        case kDocumentSettings:ShowDocumentSettings();break;
        case kApplyDocumentSettings:ApplyDocumentSettings(*message);break;
        case kToggleMinimap:fEditorSettings.minimap=!fEditorSettings.minimap;ApplyTheme();break;
        case kApplyPreferences: {
            bool semantic=fEditorSettings.semanticHighlighting;fEditorSettings.ReadFrom(*message);
            if(semantic!=fEditorSettings.semanticHighlighting) for(auto& document:fDocuments) if(document->editor) {
                auto found=fServers.find(document->serverKey);if(found!=fServers.end() && found->second.client) found->second.client->Cancel(document->semanticRequest);
                ++document->semanticSerial;document->semanticRequest=0;document->semanticVersion=-1;document->semanticTokens.clear();document->editor->SetSemanticTokens({});
            }
            ApplyTheme();fProblemsDirty=true;
            BMessage changed(kThemeLibraryChanged);changed.AddMessenger("source",BMessenger(this));changed.AddString("theme_id",fEditorSettings.themeID.c_str());be_app->PostMessage(&changed);break;
        }
        case kThemeLibraryChanged: {
            const char* id=nullptr;if(message->FindString("theme_id",&id)==B_OK && fEditorSettings.themeID==id && fEditorSettings.customTheme) {fEditorSettings.SelectTheme(id,fSettings);ApplyTheme();}
            else {PopulateThemeMenu(fThemes,kTheme,fEditorSettings.theme,fSettings,fEditorSettings.themeID);fThemes->SetTargetForItems(this);}break;
        }
        case kToggleProblems:fTerminalSplit->SetItemCollapsed(2,!fTerminalSplit->IsItemCollapsed(2));fProblemsDirty=true;UpdateProblems();break;
        case kNextProblem:NavigateProblem(1);break;
        case kPreviousProblem:NavigateProblem(-1);break;
        case kJumpProblem: {int64 document=0,serial=0,index=-1;if(message->FindInt64("document",&document)==B_OK && message->FindInt64("serial",&serial)==B_OK && message->FindInt64("index",&index)==B_OK && index>=0) JumpProblem(document,serial,index);break;}
        case kRestartLanguages:ResetLanguages();LanguageTick();break;
        case kTheme: {
            const char* name;int32 index;
            if(message->FindString("theme_id",&name)==B_OK) { fEditorSettings.SelectTheme(name,fSettings);ApplyTheme(); }
            else if(message->FindString("theme_name",&name)==B_OK) ApplyTheme(ThemeIndex(name));
            else if(message->FindInt32("index",&index)==B_OK) ApplyTheme(index);
            break;
        }
        case kToggleTerminal:
            if(fTerminal->Empty()) NewTerminal();
            else {
                bool show=fTerminalSplit->IsItemCollapsed(1);fTerminalSplit->SetItemCollapsed(1,!show);
                if(show) { ++fFocusSerial;fTerminal->SelectTerminal(fTerminal->IndexForMessage(*message)); }
                else FocusWorkspace();
            }
            break;
        case kToggleSidebar:fSidebarSplit->SetItemCollapsed(0,!fSidebarSplit->IsItemCollapsed(0));break;
        case kToggleGit:++fFocusSerial;fModeLayout->SetVisibleItem(fModeLayout->VisibleIndex()==0?1:0);break;
        case kNewTerminal:NewTerminal();break;
        case kSelectTerminal:++fFocusSerial;fTerminal->SelectTerminal(fTerminal->IndexForMessage(*message));break;
        case kCloseTerminal:fTerminal->CloseTerminal(fTerminal->IndexForMessage(*message));FinishTerminalClose();break;
        case kCloseAllTerminals:fTerminal->CloseTerminals();FinishTerminalClose();break;
        case kCloseOtherTerminals:
            if(auto index=fTerminal->IndexForMessage(*message);index>=0) fTerminal->CloseTerminals(index);
            break;
        case kTerminalState:fTerminal->UpdateTabs();break;
        case kTerminalFocus:++fFocusSerial;break;
        case kRefresh:if(!fProject.empty()) { LoadDirectory(fProject);fGit->Refresh();RefreshIndex(); }break;
        case kFind:ShowFind(message->GetBool("hide",false));break;
        case kFindChanged:case kFindScope:case kFindRefresh:case kFindHistory:
        case kFindNext:case kFindPrevious:case kReplace:case kReplaceAll:
            if(message->what==kFindHistory) { const char* query=nullptr;if(message->FindString("query",&query)==B_OK) fFindText->SetText(query); }
            RunFind(message->what);break;
        case kProjectReplace:PreviewReplacement(*message);break;
        case kRenameSymbol: {
            void* source=nullptr;if(message->FindPointer("editor",&source)!=B_OK) source=editor;
            RenameSymbol(ByEditor(source)?static_cast<Editor*>(source):nullptr);break;
        }
        case kRenameSubmit:SubmitRename(*message);break;
        case kRenameDismiss: {
            int64 serial=0;message->FindInt64("serial",&serial);
            if(serial==fRenameSerial) { ++fRenameSerial;ClearRenameBorrowed(); }
            break;
        }
        case kEditApply: {
            int64 preview=0;if(message->FindInt64("preview",&preview)!=B_OK || preview!=fEditSerial) break;
            if(!fApplyingEdit && fEditPlan) {
                BMessage omit;for(int32 i=0;message->FindMessage("omit",i,&omit)==B_OK;++i) { int32 f=-1,m=-1;omit.FindInt32("file",&f);omit.FindInt32("match",&m);
                    if(f>=0 && size_t(f)<fEditPlan->files.size() && m>=0 && size_t(m)<fEditPlan->files[f].edits.size() && !fEditPlan->rename) fEditPlan->files[f].edits[m].selected=false;
                }
                bool restore=false;message->FindBool("restore",&restore);ApplyProjectEdit(restore);
            }break;
        }
        case kEditUndo:UndoProjectEdit();break;
        case kEditCancel:case kEditRefresh: {
            int64 preview=0;if(message->FindInt64("preview",&preview)!=B_OK || preview!=fEditSerial) break;
            if(message->what==kEditCancel) fCancelEdit=true;
            else if(!fApplyingEdit) { if(fEditPlan && fEditPlan->rename) RenameSymbol(editor);else PreviewReplacement(fReplaceRequest); }
            break;
        }
        case kQuickOpen:Search(false);break;
        case kProjectSearch:Search(true);break;
        case kGoToLine:PromptLine();break;
        case kGoToResult: {
            // The status bar's "Ln, Col" round-trips: its column expands tabs.
            const char* value;if(editor && message->FindString("value",&value)==B_OK) {
                auto location=ParseLineColumn(value);
                if(!location) Notice(std::string("Go to Line: enter a line number or line:column, such as 12 or 12:5 (not \"")+value+"\").");
                else { RecordJump();editor->GoToVisualColumn(location->line,location->column); }
            }
            break;
        }
        case kCopyPermalink:CopyPermalink();break;
        case kFileHistory:
            if(d && !d->path.empty() && !fGitRoot.empty()) { fModeLayout->SetVisibleItem(int32(1));std::error_code error;auto relative=fs::relative(d->path,fGitRoot,error).string();if(!error) fGit->ShowFileHistory(relative); }break;
        case kGitRefresh:case kGitFetch:case kGitPull:case kGitPush:fGit->MessageReceived(message);break;
        case kZoomIn:if(editor) editor->SendMessage(SCI_ZOOMIN);break;
        case kZoomOut:if(editor) editor->SendMessage(SCI_ZOOMOUT);break;
        case kWrap:if(editor) editor->SendMessage(SCI_SETWRAPMODE,editor->SendMessage(SCI_GETWRAPMODE)==SC_WRAP_NONE?SC_WRAP_WORD:SC_WRAP_NONE);break;
        case kShowWhitespace:if(editor) editor->SendMessage(SCI_SETVIEWWS,editor->SendMessage(SCI_GETVIEWWS)==SCWS_INVISIBLE?SCWS_VISIBLEALWAYS:SCWS_INVISIBLE);break;
        default:BWindow::MessageReceived(message);
    }
}
}
