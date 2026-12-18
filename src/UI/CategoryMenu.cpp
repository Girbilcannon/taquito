#include "CategoryMenu.h"
#include "../Core/MenuState.h"
#include "../imgui/imgui.h"
#include "../imgui/imgui_internal.h"
#include <cstdint>
#include <algorithm>
#include <cmath>

namespace {
// The main menu is a regular window. Its own child popup must not block
// sibling rows (including checkboxes and leaves) from receiving mouse hover.
struct ParentMenuHover {
    ImGuiWindow* window=ImGui::GetCurrentWindow();
    ImGuiWindow* previous=GImGui->NavWindow;
    bool active=false;
    explicit ParentMenuHover(bool taco) {
        if(!taco || !previous || !(previous->Flags & ImGuiWindowFlags_ChildMenu)) return;
        for(auto* parent=previous->ParentWindow; parent; parent=parent->ParentWindow)
            if(parent==window) { active=true; GImGui->NavWindow=window; break; }
    }
    ~ParentMenuHover() {
        if(active && GImGui->NavWindow==window)
            for(const auto& popup:GImGui->OpenPopupStack)
                if(popup.Window==previous) { GImGui->NavWindow=previous; break; }
    }
};
void Tip(const TacoPack::Category& category,bool hovered) {
    if(hovered&&category.achievementComplete){ImGui::SetTooltip("Achievement complete for the connected API account.");return;}
    if(hovered&&category.achievementActivated){ImGui::SetTooltip("Activated locally; not yet confirmed by the API.");return;}
    if(hovered && !category.parent && category.containsLua && AppSettings::Get().luaScriptAlerts) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize()*32.0f);
        ImGui::TextUnformatted("This pack contains Lua scripts for more advanced features. Taquito does not support Lua scripts. If you need access to these features, your best option is to run Blish HUD and install the Pathing Module.");
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
        return;
    }
    if(auto* text=TacoPack::Attribute(category.style,"tip-description"); text && !text->empty() && hovered)
        ImGui::SetTooltip("%s",text->c_str());
}
bool HasChildren(const TacoPack::Category& category) {
    for(const auto& child:category.children) if(!child->hidden && !child->searchFiltered) return true;
    return false;
}
std::string ContextId(const TacoPack::Category& category) {
    return "##NextTier_"+std::to_string(reinterpret_cast<std::uintptr_t>(&category));
}
void NextTierMenu(TacoPack::Category& category,bool checkboxClicked,bool taco,void (*changed)(),CategoryMenu::CopyAction copy) {
    if(category.children.empty() && category.copyText.empty()) return;
    const auto id=ContextId(category);
    bool clicked=checkboxClicked;
    {
        ParentMenuHover hover(taco);
        clicked |= ImGui::IsItemHovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Right);
    }
    if(clicked)
        ImGui::OpenPopup(id.c_str());
    if(ImGui::BeginPopup(id.c_str())) {
        if(!category.copyText.empty() && ImGui::MenuItem("Copy text",nullptr,false,
            copy && AppSettings::Get().clipboardMode!=AppSettings::ClipboardMode::Never)) copy(category.copyText,category.copyMessage);
        if(!category.children.empty() && ImGui::MenuItem("Enable All")) {
            bool modified=false;
            for(auto& child:category.children) {
                if(!child->hidden && !child->searchFiltered && !child->separator && !child->achievementComplete && !child->achievementActivated && !child->visible) {
                    child->visible=true; modified=true;
                }
            }
            if(modified && changed) changed();
        }
        if(!category.children.empty() && ImGui::MenuItem("Disable Next Tier")) {
            bool modified=false;
            for(auto& child:category.children) {
                // Only direct child checkboxes; no recursive changes.
                if(!child->hidden && !child->searchFiltered && !child->separator && child->visible) {
                    child->visible=false; modified=true;
                }
            }
            if(modified && changed) changed();
        }
        ImGui::EndPopup();
    }
}
bool TowardOpenChild(ImGuiWindow*parent){
    auto&g=*GImGui;const auto level=g.BeginPopupStack.Size;
    if(g.HoveredWindow!=parent||g.OpenPopupStack.Size<=level||g.OpenPopupStack[level].SourceWindow!=parent)return false;
    auto*child=g.OpenPopupStack[level].Window;if(!child||!(child->Flags&ImGuiWindowFlags_ChildMenu))return false;
    const auto rect=child->Rect();ImVec2 a{g.IO.MousePos.x-g.IO.MouseDelta.x,g.IO.MousePos.y-g.IO.MouseDelta.y};
    const bool right=parent->Pos.x<child->Pos.x;ImVec2 b=right?rect.GetTL():rect.GetTR(),c=right?rect.GetBL():rect.GetBR();
    const float extra=std::clamp(std::abs(a.x-b.x)*.3f,5.0f,30.0f);a.x+=right?-.5f:.5f;
    b.y=a.y+std::max(b.y-extra-a.y,-100.0f);c.y=a.y+std::min(c.y+extra-a.y,100.0f);
    return ImTriangleContainsPoint(a,b,c,g.IO.MousePos);
}
bool VisibilityCheckbox(const TacoPack::Category& category,bool* visible) {
    const bool locked=category.achievementComplete||category.achievementActivated;
    if(locked){ImGui::PushItemFlag(ImGuiItemFlags_Disabled,true);ImGui::PushStyleVar(ImGuiStyleVar_Alpha,ImGui::GetStyle().Alpha*.5f);}
    const bool changed=ImGui::Checkbox("##toggle",visible);
    if(locked){ImGui::PopStyleVar();ImGui::PopItemFlag();}
    return changed;
}
// Keep the reversed layout local to Taquito; never change shared ImGui menu policy.
void Reversed(TacoPack::Category& category,void (*changed)(),CategoryMenu::CopyAction copy) {
    auto* parent=ImGui::GetCurrentWindow();auto&g=*GImGui;const auto&skin=ImGui::GetStyle();
    ImGui::PushID(&category);
    const bool marked=!category.parent&&category.containsLua&&AppSettings::Get().luaScriptAlerts;
    const auto name=category.name+(marked?" (Contains Lua)":"");
    if(category.separator){
        ImGui::Separator();
        const auto text=ImGui::CalcTextSize(name.c_str());
        ImGui::SetCursorPosX(ImGui::GetCursorPosX()+std::max(0.0f,ImGui::GetContentRegionAvail().x-text.x));
        if(copy&&!category.copyText.empty()&&AppSettings::Get().clipboardMode!=AppSettings::ClipboardMode::Never){
            if(ImGui::Selectable(name.c_str(),false,ImGuiSelectableFlags_DontClosePopups))copy(category.copyText,category.copyMessage);
        }else ImGui::TextDisabled("%s",name.c_str());
        Tip(category,ImGui::IsItemHovered());NextTierMenu(category,false,true,changed,copy);ImGui::PopID();return;
    }
    const bool children=HasChildren(category);const float height=ImGui::GetFrameHeight(),arrow=ImGui::GetFontSize();
    const auto start=ImGui::GetCursorScreenPos();const auto text=ImGui::CalcTextSize(name.c_str());
    ImGui::Dummy({arrow,height});ImGui::SameLine();
    bool visible=category.visible,checkboxContext=false;
    {ParentMenuHover hover(true);
        if(VisibilityCheckbox(category,&visible)){category.visible=visible;if(changed)changed();}
        checkboxContext=ImGui::IsItemHovered()&&ImGui::IsMouseReleased(ImGuiMouseButton_Right);
    }
    ImGui::SameLine();const auto labelStart=ImGui::GetCursorScreenPos();
    const auto id=parent->GetID("##ReversedChildren");bool opened=ImGui::IsPopupOpen(id,ImGuiPopupFlags_None);
    const ImGuiSelectableFlags childFlags=children ? static_cast<ImGuiSelectableFlags>(
        ImGuiSelectableFlags_NoHoldingActiveID|ImGuiSelectableFlags_SelectOnClick) : 0;
    const ImGuiSelectableFlags rowFlags=static_cast<ImGuiSelectableFlags>(ImGuiSelectableFlags_DontClosePopups)|
        static_cast<ImGuiSelectableFlags>(ImGuiSelectableFlags_SpanAvailWidth)|childFlags;
    bool pressed=false;
    {ParentMenuHover hover(true);pressed=ImGui::Selectable("##ReversedRow",opened,rowFlags,{text.x,height});}
    const auto end=ImGui::GetItemRectMax();const ImRect row(start,{end.x,start.y+height});
    const bool hovered=g.HoveredWindow==parent&&row.Contains(ImGui::GetIO().MousePos);
    const auto color=ImGui::GetColorU32(category.achievementComplete||category.achievementActivated?ImGuiCol_TextDisabled:ImGuiCol_Text);
    if(children)ImGui::RenderArrow(parent->DrawList,{start.x,start.y+(height-arrow)*.5f},color,ImGuiDir_Left);
    parent->DrawList->PushClipRect(labelStart,{end.x,start.y+height},true);
    parent->DrawList->AddText({std::max(labelStart.x,end.x-text.x),start.y+skin.FramePadding.y},color,name.c_str());
    parent->DrawList->PopClipRect();
    Tip(category,hovered);checkboxContext|=hovered&&ImGui::IsMouseReleased(ImGuiMouseButton_Right);
    NextTierMenu(category,checkboxContext,true,changed,copy);
    const bool context=ImGui::IsPopupOpen(ContextId(category).c_str());
    bool navOpen=g.NavId==parent->DC.LastItemId&&g.NavMoveRequest&&g.NavMoveDir==ImGuiDir_Left;
    if(navOpen)ImGui::NavMoveRequestCancel();
    const auto level=g.BeginPopupStack.Size;
    const bool otherContext=g.OpenPopupStack.Size>level&&g.OpenPopupStack[level].Window&&
        !(g.OpenPopupStack[level].Window->Flags&ImGuiWindowFlags_ChildMenu);
    const bool towardChild=TowardOpenChild(parent);
    const bool request=children&&!context&&!otherContext&&((hovered&&!towardChild)||pressed||navOpen);
    if(request&&!opened){
        const bool switching=g.OpenPopupStack.Size>level;
        ImGui::OpenPopupEx(id);opened=true;
        if(switching){ImGui::PopID();return;} // A shared popup level must not append two sibling menus in one frame.
    }
    if(!children){
        if(pressed&&!category.achievementComplete&&!category.achievementActivated){category.visible=!category.visible;if(changed)changed();}
        if(hovered&&!context&&!otherContext&&(pressed||!towardChild)&&g.OpenPopupStack.Size>level&&g.OpenPopupStack[level].SourceWindow==parent)
            ImGui::ClosePopupToLevel(level,true);
    }
    if(children&&opened&&!context){
        const auto screen=ImGui::GetIO().DisplaySize;const float margin=std::max(1.0f,skin.DisplaySafeAreaPadding.x);
        const float right=std::clamp(parent->Pos.x+skin.ItemInnerSpacing.x,margin+1,std::max(margin+1,screen.x-margin));
        const float available=std::max(1.0f,right-margin),maxHeight=std::max(1.0f,screen.y-2*margin);
        float estimated=skin.WindowPadding.y*2;
        for(const auto&child:category.children)if(!child->hidden&&!child->searchFiltered)estimated+=ImGui::GetFrameHeightWithSpacing()+5;
        if(g.OpenPopupStack.Size>level&&g.OpenPopupStack[level].PopupId==id&&g.OpenPopupStack[level].Window)
            estimated=g.OpenPopupStack[level].Window->Size.y;
        const float y=std::clamp(start.y-skin.WindowPadding.y,margin,std::max(margin,screen.y-margin-std::min(estimated,maxHeight)));
        ImGui::SetNextWindowPos({right,y},ImGuiCond_Always,{1,0});
        ImGui::SetNextWindowSizeConstraints({std::min(120.0f,available),1},{std::min(480.0f,available),maxHeight});
        ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize,{1,1});
        ImGuiWindowFlags flags=ImGuiWindowFlags_ChildMenu|ImGuiWindowFlags_AlwaysAutoResize|ImGuiWindowFlags_NoMove|
            ImGuiWindowFlags_NoTitleBar|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoNavFocus;
        if(parent->Flags&(ImGuiWindowFlags_Popup|ImGuiWindowFlags_ChildMenu))flags|=ImGuiWindowFlags_ChildWindow;
        const bool began=ImGui::BeginPopupEx(id,flags);ImGui::PopStyleVar();
        if(began){
            for(auto&child:category.children)CategoryMenu::Draw(*child,AppSettings::NestingStyle::TacoReversed,changed,copy);
            if(g.NavWindow==ImGui::GetCurrentWindow()&&g.NavMoveDir==ImGuiDir_Right&&ImGui::NavMoveRequestButNoResultYet()){
                ImGui::ClosePopupToLevel(g.BeginPopupStack.Size-1,true);ImGui::NavMoveRequestCancel();
            }
            ImGui::EndPopup();
        }
    }
    ImGui::PopID();
}
}
void CategoryMenu::Draw(TacoPack::Category& category,AppSettings::NestingStyle style,void (*changed)(),CopyAction copy) {
    if(category.hidden || category.searchFiltered) return;
    if(style==AppSettings::NestingStyle::TacoReversed){Reversed(category,changed,copy);return;}
    if(style==AppSettings::NestingStyle::Taco) ImGui::PushID(&category);
    else ImGui::PushID(category.key.c_str());
    const bool markLua=!category.parent && category.containsLua && AppSettings::Get().luaScriptAlerts;
    const auto displayName=category.name+(markLua ? " (Contains Lua)" : "");
    if(category.separator) {
        ImGui::Separator();
        if(copy && !category.copyText.empty() && AppSettings::Get().clipboardMode!=AppSettings::ClipboardMode::Never) {
            ParentMenuHover hover(style==AppSettings::NestingStyle::Taco);
            ImGui::PushStyleColor(ImGuiCol_Text,ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            if(ImGui::Selectable(displayName.c_str(),false,ImGuiSelectableFlags_DontClosePopups))
                copy(category.copyText,category.copyMessage);
            ImGui::PopStyleColor();
        } else ImGui::TextDisabled("%s",displayName.c_str());
        Tip(category,ImGui::IsItemHovered());
        NextTierMenu(category,false,style==AppSettings::NestingStyle::Taco,changed,copy); ImGui::PopID(); return;
    }
    bool visible=category.visible;
    bool checkboxContext=false;
    {
        ParentMenuHover hover(style==AppSettings::NestingStyle::Taco);
        if(VisibilityCheckbox(category,&visible)) {
            category.visible=visible; if(changed) changed();
        }
        checkboxContext=ImGui::IsItemHovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Right);
    }
    ImGui::SameLine();
    if(style==AppSettings::NestingStyle::Taco) {
        ImGui::PopID();
        // Sibling BeginMenu calls must share the same parent ID scope for
        // ImGui to recognize them as one menu set. Keep uniqueness in labels.
        const auto label=displayName+"###category_"+
            std::to_string(reinterpret_cast<std::uintptr_t>(&category));
        // ImGui's native submenu handles hover delay, right arrows and crossing
        // into a child popup without closing it. Checkboxes keep popups open.
        if(HasChildren(category)) {
            auto* parentWindow=ImGui::GetCurrentWindow();
            if(category.achievementComplete||category.achievementActivated)ImGui::PushStyleColor(ImGuiCol_Text,ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            const bool opened=ImGui::BeginMenu(label.c_str(),!ImGui::IsPopupOpen(ContextId(category).c_str()));
            if(category.achievementComplete||category.achievementActivated)ImGui::PopStyleColor();
            // BeginMenu enters the child popup; test the row in its parent window.
            const bool hovered=GImGui->HoveredWindow==parentWindow &&
                parentWindow->DC.LastItemRect.Contains(ImGui::GetIO().MousePos);
            if(opened) {
                for(auto& child:category.children) Draw(*child,style,changed,copy);
                ImGui::EndMenu();
            }
            Tip(category,hovered);
        } else {
            ParentMenuHover hover(true);
            if(category.achievementComplete||category.achievementActivated)ImGui::PushStyleColor(ImGuiCol_Text,ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            const bool pressed=ImGui::Selectable(label.c_str(),false,ImGuiSelectableFlags_DontClosePopups);
            if(category.achievementComplete||category.achievementActivated)ImGui::PopStyleColor();
            if(pressed&&!category.achievementComplete&&!category.achievementActivated) {
                category.visible=!category.visible; if(changed) changed();
            }
            Tip(category,ImGui::IsItemHovered());
        }
        NextTierMenu(category,checkboxContext,true,changed,copy);
        return;
    } else {
        bool expanded=false;
        if(category.achievementComplete||category.achievementActivated)ImGui::PushStyleColor(ImGuiCol_Text,ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        if(!HasChildren(category)) ImGui::TextUnformatted(displayName.c_str());
        else {
            if(const auto saved=MenuState::Expanded(category.key))ImGui::SetNextItemOpen(*saved,ImGuiCond_Always);
            expanded=ImGui::TreeNodeEx((displayName+"###"+category.name).c_str(),ImGuiTreeNodeFlags_SpanAvailWidth);
            MenuState::Observe(category.key,expanded);
        }
        if(category.achievementComplete||category.achievementActivated)ImGui::PopStyleColor();
        Tip(category,ImGui::IsItemHovered());
        NextTierMenu(category,checkboxContext,false,changed,copy);
        if(expanded) {
            for(auto& child:category.children) Draw(*child,style,changed,copy);
            ImGui::TreePop();
        }
    }
    ImGui::PopID();
}
