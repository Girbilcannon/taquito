#pragma once
#include "../Core/AddonLifetime.h"
#include "../Core/AppSettings.h"
#include "../imgui/imgui.h"
#include "../imgui/imgui_internal.h"
#include <algorithm>
#include <array>

// UI-thread presentation only. No rendering/category/bridge state belongs here.
namespace EdgeDrawers {
enum class Id { QuickMenu=0,ControlHUD=1,Presets=2 };
struct Panel {
    bool open=false,waitForEntry=false,blockedHover=false,tabHovered=false;
    bool configured=false,lastEnabled=false,clipped=false,fitPending=false;int edge=0;
    float progress=0,compactWidth=0;double lastHover=0;int advancedFrame=-1,openedFrame=-1;
    ImVec2 size{340,300};
};
struct Runtime {std::array<Panel,3> panels;std::array<ImVec2,4> strips{};std::array<bool,4> edgeHovered{};bool presetsAvailable=false,tabsVisible=true,outsideClick=false;};
inline AddonLifetime::Storage<Runtime> storage;
inline auto& State(){return storage.Get();}
inline size_t Index(Id id){return static_cast<size_t>(id);}
inline const AppSettings::Drawer& Config(Id id){return AppSettings::Get().drawers[Index(id)];}
inline bool Available(Id id){return id!=Id::Presets||State().presetsAvailable;}
inline bool Enabled(Id id){return Available(id)&&Config(id).enabled;}
inline bool AnyEnabled(){for(size_t i=0;i<3;++i)if(Config(static_cast<Id>(i)).enabled&&Available(static_cast<Id>(i)))return true;return false;}
inline void SetAvailability(bool presets){State().presetsAvailable=presets;}
inline void ToggleTabs(){State().tabsVisible=!State().tabsVisible;if(!State().tabsVisible)for(auto&p:State().panels){p.open=false;p.progress=0;p.waitForEntry=false;p.blockedHover=true;}}
inline float Ease(float progress){return progress*progress*(3-2*progress);}
inline void Advance(Id id){auto&p=State().panels[Index(id)];if(p.advancedFrame==ImGui::GetFrameCount())return;p.advancedFrame=ImGui::GetFrameCount();
    const float delta=std::clamp(ImGui::GetIO().DeltaTime,0.0f,.05f)/.18f;p.progress=std::clamp(p.progress+(p.open?delta:-delta),0.0f,1.0f);}
inline bool IsOpen(Id id){return Enabled(id)&&State().panels[Index(id)].open;}
inline void Reset(){State()={};}
inline void Close(Id id){auto&p=State().panels[Index(id)];p.open=false;p.waitForEntry=false;p.blockedHover=true;}
inline void Open(Id id,bool /*external*/=true){
    if(!Enabled(id))return;
    State().tabsVisible=true;
    const auto edge=Config(id).edge;
    for(size_t i=0;i<3;++i)if(i!=Index(id)&&AppSettings::Get().drawers[i].enabled&&AppSettings::Get().drawers[i].edge==edge)Close(static_cast<Id>(i));
    auto&p=State().panels[Index(id)];p.open=true;p.openedFrame=ImGui::GetFrameCount();p.waitForEntry=Config(id).hover;p.blockedHover=false;p.lastHover=ImGui::GetTime();
}
inline void Toggle(Id id,bool&floating){if(Enabled(id)){if(IsOpen(id))Close(id);else Open(id);floating=IsOpen(id);}else floating=!floating;}
inline void Show(Id id,bool&floating){if(Enabled(id))Open(id);floating=true;}
inline const char* Title(Id id,const char*normal){
    if(!Enabled(id))return normal;
    constexpr const char*titles[]={"Taquito##DrawerQuickMenu","Taquito Control HUD##DrawerControlHUD","Presets##DrawerPresets"};return titles[Index(id)];
}
inline ImVec2 Limit(Id id){
    auto screen=ImGui::GetIO().DisplaySize;const auto edge=static_cast<int>(Config(id).edge);const auto strip=State().strips[edge];
    return {std::max(1.0f,screen.x-(edge<2?strip.x:0)),std::max(1.0f,screen.y-(edge>=2?strip.y:0))};
}
inline ImVec2 Position(int edge,float offset,ImVec2 size,ImVec2 screen,ImVec2 /*strip*/,float progress){
    const float t=(std::clamp(offset,-1.0f,1.0f)+1)*.5f;
    const float ease=Ease(progress);
    if(edge==0)return {-size.x*(1-ease),(screen.y-size.y)*t};
    if(edge==1)return {screen.x-size.x*ease,(screen.y-size.y)*t};
    if(edge==2)return {(screen.x-size.x)*t,-size.y*(1-ease)};
    return {(screen.x-size.x)*t,screen.y-size.y*ease};
}
inline ImGuiWindowFlags Flags(Id id){return Enabled(id)?ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoCollapse|ImGuiWindowFlags_NoFocusOnAppearing|(!IsOpen(id)?ImGuiWindowFlags_NoInputs:0):0;}
inline bool Prepare(Id id,bool&floating){
    auto&p=State().panels[Index(id)];const auto&cfg=Config(id);p.clipped=false;
    if(Enabled(id)&&!State().tabsVisible){floating=false;p.open=false;p.progress=0;return false;}
    if(!p.configured||p.lastEnabled!=Enabled(id)||p.edge!=static_cast<int>(cfg.edge)){
        const bool had=p.configured,was=p.lastEnabled;p.configured=true;p.lastEnabled=Enabled(id);p.edge=static_cast<int>(cfg.edge);
        if(p.lastEnabled){p.progress=0;p.advancedFrame=-1;if(had)p.open=false;if(floating)Open(id);
            // Edge changes must not reuse a stretched auto-fit window width.
            p.fitPending=true;}
        else if(had&&was){floating=p.open;p.open=false;p.progress=0;p.waitForEntry=false;}
    }
    if(!Enabled(id))return floating;
    Advance(id);floating=p.open;
    if(p.progress<=0&&!p.open)return false;
    if(p.fitPending){ImGui::SetNextWindowSize(id==Id::Presets?ImVec2{330,260}:ImVec2{id==Id::QuickMenu?p.compactWidth:0,0},ImGuiCond_Always);p.fitPending=false;}
    const auto limit=Limit(id);p.size={std::clamp(p.size.x,1.0f,limit.x),std::clamp(p.size.y,1.0f,limit.y)};
    const auto pos=Position(p.edge,AppSettings::Get().drawerOffsets[p.edge],p.size,ImGui::GetIO().DisplaySize,State().strips[p.edge],p.progress);
    ImGui::SetNextWindowPos(pos,ImGuiCond_Always);
    ImGui::SetNextWindowSizeConstraints({1,1},limit);
    return true;
}
// Clip the sliding window at the screen boundary; tabs follow its leading edge.
inline void Clip(Id id){
    if(!Enabled(id))return;
    auto&p=State().panels[Index(id)];auto*w=ImGui::GetCurrentWindow();
    const auto screen=ImGui::GetIO().DisplaySize;
    ImRect area{{0,0},screen};
    w->OuterRectClipped.ClipWith(area);
    for(auto&cmd:w->DrawList->CmdBuffer){cmd.ClipRect.x=std::max(cmd.ClipRect.x,area.Min.x);cmd.ClipRect.y=std::max(cmd.ClipRect.y,area.Min.y);
        cmd.ClipRect.z=std::max(cmd.ClipRect.x,std::min(cmd.ClipRect.z,area.Max.x));cmd.ClipRect.w=std::max(cmd.ClipRect.y,std::min(cmd.ClipRect.w,area.Max.y));}
    ImGui::PushClipRect(area.Min,area.Max,true);p.clipped=true;
}
inline bool Related(ImGuiWindow*window,ImGuiWindow*parent){for(auto*w=window;w;w=w->ParentWindow)if(w==parent)return true;return false;}
inline void Finish(Id id,bool&floating){
    if(!Enabled(id))return;
    auto&p=State().panels[Index(id)];auto*w=ImGui::GetCurrentWindow();p.size=ImGui::GetWindowSize();
    if(p.progress>=1&&id==Id::QuickMenu)p.compactWidth=p.size.x;
    if(!floating&&p.open)Close(id); // Title X / existing close actions remain authoritative.
    const bool panelHovered=Related(GImGui->HoveredWindow,w)&&
        (GImGui->HoveredWindow!=w||w->OuterRectClipped.Contains(ImGui::GetIO().MousePos));
    bool pointer=State().edgeHovered[p.edge]||p.tabHovered||panelHovered;
    bool protectedInput=ImGui::IsMouseDown(0)&&Related(GImGui->ActiveIdWindow,w);
    for(const auto&popup:GImGui->OpenPopupStack)if(popup.Window&&Related(popup.Window,w))protectedInput=true;
    if(!pointer&&!protectedInput)p.blockedHover=false;
    // The initiating hover is not an entry into the newly positioned drawer.
    // Wait until both the opening panel and any retiring same-edge panel settle.
    bool settled=p.progress>=1&&ImGui::GetFrameCount()>p.openedFrame;
    for(size_t i=0;i<3;++i)if(i!=Index(id)&&Enabled(static_cast<Id>(i))&&
        Config(static_cast<Id>(i)).edge==Config(id).edge&&State().panels[i].progress>0)settled=false;
    if(pointer||protectedInput){p.lastHover=ImGui::GetTime();if(pointer&&settled)p.waitForEntry=false;}
    if(Config(id).hover&&p.open&&!p.waitForEntry&&!pointer&&!protectedInput&&ImGui::GetTime()-p.lastHover>.25)Close(id);
    if(!Config(id).hover&&AppSettings::Get().quickCloseMenu&&p.open&&State().outsideClick&&
       ImGui::GetFrameCount()>p.openedFrame&&!pointer&&!protectedInput)Close(id);
    floating=p.open;
    if(p.clipped){ImGui::PopClipRect();p.clipped=false;}
}
inline void DrawTabs(bool presetsAvailable,ImTextureID taquitoIcon=nullptr,bool outsideClick=false){
    State().presetsAvailable=presetsAvailable;State().outsideClick=outsideClick;State().edgeHovered={};
    for(int i=0;i<3;++i)State().outsideClick|=ImGui::IsMouseReleased(i);
    for(size_t i=0;i<3;++i){auto&p=State().panels[i];p.tabHovered=false;if(!Available(static_cast<Id>(i))){p.open=false;p.progress=0;}}
    if(!State().tabsVisible)return;
    const char*labels[]={"Taquito Menu","Control HUD","Presets"};
    const auto screen=ImGui::GetIO().DisplaySize;if(screen.x<=0||screen.y<=0)return;
    for(int edge=0;edge<4;++edge){
        std::array<size_t,3>items{};size_t count=0;float width=0;
        for(size_t i=0;i<3;++i)if(Enabled(static_cast<Id>(i))&&static_cast<int>(Config(static_cast<Id>(i)).edge)==edge){items[count++]=i;width=std::max(width,ImGui::CalcTextSize(labels[i]).x+16);}
        if(!count){State().strips[edge]={};continue;}
        const float height=std::max(28.0f,ImGui::GetFontSize()+12);
        ImVec2 size=edge<2?ImVec2{height,height*count}:ImVec2{width*count,height};
        size.x=std::min(size.x,screen.x);size.y=std::min(size.y,screen.y);State().strips[edge]=size;
        const float t=(AppSettings::Get().drawerOffsets[edge]+1)*.5f;
        float extent=0;
        for(size_t n=0;n<count;++n){auto id=static_cast<Id>(items[n]);Advance(id);const auto&p=State().panels[items[n]];extent=std::max(extent,(edge<2?p.size.x:p.size.y)*Ease(p.progress));}
        extent=std::clamp(extent,0.0f,std::max(0.0f,edge<2?screen.x-size.x:screen.y-size.y));
        const ImVec2 pos=edge<2?ImVec2{edge==0?extent:screen.x-extent-size.x,(screen.y-size.y)*t}:ImVec2{(screen.x-size.x)*t,edge==2?extent:screen.y-extent-size.y};
        ImGui::SetNextWindowPos(pos);ImGui::SetNextWindowSize(size);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize,{1,1});ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{0,0});ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{0,0});
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding,0);ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize,0);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{8,5});ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding,2);ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign,{.5f,.5f});
        ImGui::PushID(edge);
        char title[64];ImFormatString(title,sizeof(title),"##TaquitoEdgeTabs%d",edge);
        if(ImGui::Begin(title,nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoFocusOnAppearing|ImGuiWindowFlags_NoNavFocus)){
            for(size_t n=0;n<count;++n){auto i=items[n];auto id=static_cast<Id>(i);auto&p=State().panels[i];
                if(edge>=2&&n)ImGui::SameLine(0,0);
                ImGui::PushID(static_cast<int>(i));if(p.open)ImGui::PushStyleColor(ImGuiCol_Button,ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                bool pressed=false;
                if(edge<2){
                    const auto start=ImGui::GetCursorScreenPos();const ImVec2 cell{size.x,size.y/static_cast<float>(count)};
                    pressed=ImGui::InvisibleButton("##DrawerIcon",cell);auto*draw=ImGui::GetWindowDrawList();
                    draw->AddRectFilled(start,{start.x+cell.x,start.y+cell.y},ImGui::GetColorU32(p.open?ImGuiCol_ButtonActive:ImGui::IsItemHovered()?ImGuiCol_ButtonHovered:ImGuiCol_Button),2);
                    const ImVec2 a{start.x+6,start.y+6},b{start.x+cell.x-6,start.y+cell.y-6};const auto color=ImGui::GetColorU32(ImGuiCol_Text);
                    if(i==0&&taquitoIcon)draw->AddImage(taquitoIcon,a,b);
                    else if(i==0){ // Texture-unavailable fallback: compact taco outline.
                        draw->AddBezierCubic({a.x,b.y},{a.x,a.y-4},{b.x,a.y-4},{b.x,b.y},color,1.8f);draw->AddLine({a.x,b.y},{b.x,b.y},color,1.8f);
                        draw->AddLine({a.x+4,a.y+6},{b.x-4,a.y+6},color,1.5f);
                    }else if(i==2){
                        draw->AddPolyline(std::array<ImVec2,5>{{{a.x,b.y},{a.x,a.y+2},{a.x+5,a.y+2},{a.x+7,a.y+5},{b.x,a.y+5}}}.data(),5,color,false,1.5f);
                        const ImVec2 front[]={{a.x,b.y},{a.x+3,a.y+7},{b.x+1,a.y+7},{b.x-2,b.y}};draw->AddConvexPolyFilled(front,4,color);
                    }else for(int row=0;row<3;++row){const float y=a.y+2+row*(b.y-a.y-4)*.5f;draw->AddLine({a.x,y},{b.x,y},color,1.5f);const float x=a.x+(b.x-a.x)*(row==1?.7f:.3f);draw->AddRectFilled({x-1.5f,y-3},{x+1.5f,y+3},color,1);}
                    if(ImGui::IsItemHovered())ImGui::SetTooltip("%s",labels[i]);
                }else pressed=ImGui::Button(labels[i],{size.x/static_cast<float>(count),size.y});
                if(p.open)ImGui::PopStyleColor();
                p.tabHovered=ImGui::IsItemHovered();State().edgeHovered[edge]|=p.tabHovered;
                if(!p.tabHovered&&!p.open&&p.progress<=0)p.blockedHover=false;
                if(Config(id).hover){if(p.tabHovered&&!p.blockedHover&&!p.open)Open(id,false);}
                else if(pressed){if(p.open)Close(id);else Open(id,false);}
                ImGui::PopID();
            }
        }ImGui::End();ImGui::PopID();ImGui::PopStyleVar(8);
    }
}
}
