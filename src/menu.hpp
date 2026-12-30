#pragma once
#include "scene.hpp"
namespace lw::menu {
constexpr int game=366,column=game+384,width=column+384,height=710,buttonW=158,buttonH=40;
constexpr int hudW=352,detailH=316,compactH=136,hudH=detailH+compactH,statsH=244;
inline bool compact(bool editing,const Settings& s) {
    return editing && !s.showVisibility && !s.freeze && !s.tint;
}
constexpr int trackX=172,trackEnd=314;
struct Layout {int x,y,w,h;};
inline Layout place(int w,int h,bool open) {
    int a=open?width:buttonW,b=open?height:buttonH;
    float scale=std::clamp(std::min((w-24.f)/a,(h-24.f)/b),.05f,1.f);
    int wide=std::max(1,int(a*scale)),high=std::max(1,int(b*scale));
    return {open?(w-wide)/2:w-12-wide,open?(h-high)/2:12,wide,high};
}
inline Layout hud(int w,int h,bool tips,bool compactPanel) {
    int b=tips?compactH:compactPanel?statsH:detailH;
    float scale=std::clamp(std::min((w-32.f)/(2*hudW),(h-38.f)/hudH),.05f,1.f);
    return {14,tips?h-int(b*scale)-14:14,int(hudW*scale),int(b*scale)};
}
inline bool contains(Layout l,int x,int y) {return x>=l.x && x<l.x+l.w && y>=l.y && y<l.y+l.h;}
inline bool overHud(int w,int h,const Settings& s,int x,int y){
    bool shortPanel=compact(true,s);
    return contains(hud(w,h,true,shortPanel),x,y) ||
        ((!shortPanel || s.metrics) && contains(hud(w,h,false,shortPanel),x,y));
}
struct Slider {const wchar_t* name; int y,low,high; int Settings::*field;int left=column;};
inline constexpr Slider sliders[]={
    {L"Шипы",84,48,maxStud,&Settings::studRange},
    {L"Кирпичики",120,64,maxBrick,&Settings::brickRange},
    {L"Рельеф, %",156,50,maxTerrain,&Settings::terrainRange},
    {L"Дальний слой, %",192,25,100,&Settings::farScale},
    {L"Растительность",228,0,localRange,&Settings::treeRange},
    {L"Дальность мира",264,256,maxView,&Settings::viewDistance},
    {L"Скорость полёта",130,1,360,nullptr,game},
    {L"Радиус кисти",284,1,12,nullptr,game},
    {L"Растения, %",550,0,100,&Settings::density,game}
};
struct Action {int x,y,w,key;const wchar_t* name;};
enum Command {Resume=1000,Remove,Build,Layer,Save,Load,Exit,Covered,Metrics,Walk};
inline constexpr Action play[]={
    {20,70,326,Resume,L"Продолжить     Esc"},
    {20,154,102,Remove,L"Разборка"},{128,154,108,Build,L"Установка"},{242,154,104,Layer,L"Слой"},
    {20,552,160,Save,L"Сохранить"},{186,552,160,Load,L"Загрузить"},
    {20,650,326,Exit,L"Выйти из игры"}
};
inline constexpr Action gameplay[]={
    {16,74,352,Walk,L"Ходить пешком    ·    F"},
    {16,155,352,'P',L"Замедлить физику в 5 раз    ·    P"},
    {16,230,352,Covered,L"Снимать перекрытые детали"},
    {16,382,352,VK_F1,L"Интерфейс    ·    F1"},
    {16,420,352,Metrics,L"Панель FPS и нагрузки"},
    {16,494,352,'T',L"Растительность    ·    T"},
    {16,650,170,'R',L"Новый мир"},{194,650,174,'9',L"К дереву   9"}
};
inline constexpr Action actions[]={
    {16,354,170,VK_F2,L""},{194,354,174,VK_F5,L""},
    {16,392,352,VK_F8,L""},
    {16,430,170,VK_F6,L"MSAA"},{194,430,174,'V',L"VSync"},
    {16,468,170,VK_F7,L"Точные шипы"},{194,468,174,'G',L"Дальние швы"},
    {16,538,170,VK_F4,L"Отсечение"},{194,538,174,'O',L"Перекрытия"},
    {16,576,170,VK_F3,L"Цвет LOD"},{194,576,174,VK_F11,L"Видимость"},
    {16,613,352,'L',L""},
    {16,650,170,VK_HOME,L"Сброс LOD"},{194,650,174,VK_F12,L"Снимок    F12"}
};
}
