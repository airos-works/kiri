// The launcher's touch presentation in air/OS Mobile (Mobile Kit): Kiri's
// file browser. A metal bar with Edit (remove recent items), the title and
// Done (back to the open editor); a table with Open Folder, Open File and
// New File, then the recent folders and files. docs/mobile.md has the details.
#include "ui/LauncherWindow.h"
#include "ui/FileIcons.h"
#include "ui/Messages.h"
#include "ui/RecentItems.h"
#include "ui/Mobile.h"
#include <Application.h>
#include <Bitmap.h>
#include <GroupLayout.h>
#include <LayoutBuilder.h>
#include <filesystem>

namespace kiri {
namespace mk=BMobileKit;
namespace {
enum:uint32 { kMobileRecent='lmrc',kMobileRemove='lmrm',kMobileEdit='lmed',kMobileDone='lmdn' };
}

void LauncherWindow::BuildMobile() {
    auto* top=new mk::MetalBar("mobile-launcher-top",mk::B_MOBILE_TOP_BAR);
    fMobileEdit=new mk::MetalButton("mobile-launcher-edit","Edit",new BMessage(kMobileEdit));
    fMobileDone=new mk::MetalButton("mobile-launcher-done","Done",new BMessage(kMobileDone));
    fMobileDone->SetToolTip("Back to the editor");
    BLayoutBuilder::Group<>(top->GroupLayout()).Add(fMobileEdit).Add(new mk::TitleView("mobile-launcher-title","Kiri"),1).Add(fMobileDone);
    fMobileTable=new mk::TableView("mobile-launcher-table");
    auto* body=new BGroupView("mobile-launcher",B_VERTICAL,0);
    BLayoutBuilder::Group<>(body).Add(top).Add(mk::Scroll("mobile-launcher-scroll",fMobileTable),1);
    body->SetExplicitMinSize(BSize(mk::TargetSize()*6,mk::TargetSize()*6));
    fMobileBody=body;
    GetLayout()->AddView(fMobileBody);
    fMobileBody->Hide();
}

void LauncherWindow::SetMobileView(bool mobile) {
    if(!fMobileBody || mobile==fMobile) return;
    fMobile=mobile;
    auto* body=FindView("launcher body");
    if(mobile) {
        body->Hide();fMobileBody->Show();
        // The shell sizes the window to its work area.
        SetFlags(Flags()&~(B_AUTO_UPDATE_SIZE_LIMITS|B_NOT_ZOOMABLE));SetSizeLimits(mk::TargetSize()*6,100000,mk::TargetSize()*6,100000);
        FillMobile();
    } else {
        fMobileTable->SetEditing(false);fMobileEdit->SetLabel("Edit");
        fMobileBody->Hide();body->Show();
        SetFlags(Flags()|B_AUTO_UPDATE_SIZE_LIMITS|B_NOT_ZOOMABLE);SetSizeLimits(0,100000,0,100000);
        GetLayout()->InvalidateLayout(true);
    }
}

void LauncherWindow::FillMobile() {
    if(!fMobileTable) return;
    fMobileTable->RemoveRows();
    auto header=[&](const char* title) { auto* row=new mk::TableRow(title);row->SetHeader(true);fMobileTable->AddItem(row); };
    auto action=[&](const char* title,const char* detail,uint32 what,mk::Glyph glyph,std::shared_ptr<const BBitmap> icon) {
        auto* row=new mk::TableRow(title,detail,new BMessage(what));
        if(icon) row->SetIcon(icon.get());else row->SetGlyph(glyph);
        row->SetAccessory(mk::B_ROW_CHEVRON);fMobileTable->AddItem(row);
    };
    header("Start");
    action("Open Folder…","A project: its files, Git and search",kOpenProject,mk::B_GLYPH_FOLDER,FileIcon("folder",true));
    action("Open File…","One file from any folder",kOpenFile,mk::B_GLYPH_FOLDER,FileIcon("file.txt"));
    action("New File","An empty document",kNewFile,mk::B_GLYPH_ADD,nullptr);
    header("Recent");
    for(size_t i=0;i<fItems.size();++i) {
        const auto& item=fItems[i];auto path=std::filesystem::path(item.path);
        auto name=path.filename().string();if(name.empty()) name=item.path;
        auto detail=std::string(item.folder?"Folder · ":"File · ")+path.parent_path().string();
        auto* open=new BMessage(kMobileRecent);open->AddInt32("item",i);
        auto* row=new mk::TableRow(name.c_str(),detail.c_str(),open);
        if(auto icon=FileIcon(item.path,item.folder)) row->SetIcon(icon.get());else row->SetGlyph(item.folder?mk::B_GLYPH_FOLDER:mk::B_GLYPH_CLOCK);
        row->SetAccessory(mk::B_ROW_CHEVRON);
        auto* remove=new BMessage(kMobileRemove);remove->AddString("path",item.path.c_str());row->SetDeleteMessage(remove);
        fMobileTable->AddItem(row);
    }
    if(fItems.empty()) fMobileTable->AddItem(new mk::TableRow("No recent folders or files yet","Items you open appear here."));
    fMobileEdit->SetEnabled(!fItems.empty());
    if(fItems.empty() && fMobileTable->IsEditing()) { fMobileTable->SetEditing(false);fMobileEdit->SetLabel("Edit"); }
    if(fMobileDone->IsHidden(fMobileDone)==fWorkspaceOpen) { if(fWorkspaceOpen) fMobileDone->Show();else fMobileDone->Hide(); }
    fMobileTable->Invalidate();
}

bool LauncherWindow::MobileMessage(BMessage* message) {
    switch(message->what) {
        case mk::B_MOBILE_VIEW_CHANGED:SetMobileView(message->GetBool("mobile",false));return true;
        case kLauncherState:fWorkspaceOpen=message->GetBool("workspace",false);FillMobile();return true;
        case kMobileRecent:OpenRecent(message->GetInt32("item",-1));return true;
        case kMobileRemove: {
            const char* path=nullptr;if(message->FindString("path",&path)==B_OK) { RecentItems(fSettings).Remove(path);Refresh(); }
            return true;
        }
        case kMobileEdit:
            fMobileTable->SetEditing(!fMobileTable->IsEditing());fMobileEdit->SetLabel(fMobileTable->IsEditing()?"Done":"Edit");
            return true;
        case kMobileDone:be_app->PostMessage(kLauncherDone);return true;
        default:return false;
    }
}
}
