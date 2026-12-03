#pragma once
#include "ui/RecentItems.h"
#include <Window.h>
#include <memory>

class BButton;class BFilePanel;class BListView;class BCardLayout;class BStringView;
namespace BMobileKit { class MetalButton;class TableView; }
namespace kiri {
class LauncherWindow:public BWindow {
public:
    explicit LauncherWindow(const std::string& settingsDirectory);
    ~LauncherWindow() override;
    void MessageReceived(BMessage* message) override;
    bool QuitRequested() override;
private:
    // air/OS Mobile: Start and Recent as a touch table (LauncherMobile.cpp).
    void BuildMobile();
    void SetMobileView(bool mobile);
    void FillMobile();
    bool MobileMessage(BMessage* message);
    bool fMobile=false,fWorkspaceOpen=false;
    BView* fMobileBody=nullptr;
    BMobileKit::TableView* fMobileTable=nullptr;
    BMobileKit::MetalButton *fMobileEdit=nullptr,*fMobileDone=nullptr;
    void Refresh();
    void OpenRecent(int32 index=-1);
    void ShowPicker(bool folder);
    std::string fSettings;
    std::vector<RecentItem> fItems;
    BListView* fRecents;
    BCardLayout* fRecentLayout;
    BButton* fOpen;
    BStringView* fHint;
    std::unique_ptr<BFilePanel> fFolderPanel,fFilePanel;
};
}
