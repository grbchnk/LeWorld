#include "physics.hpp"
#include "render.hpp"
#include "quick.hpp"
#include "stream.hpp"
#include <windowsx.h>
#include <psapi.h>
#include <chrono>
#include <fstream>
#include <format>
#include <numeric>
#include <cstring>
#include <future>
#include <random>
#include <stdexcept>
#include <string_view>
#ifdef _MSC_VER
#include <intrin.h>
#endif

extern "C" {
__declspec(dllexport) DWORD NvOptimusEnablement=1;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance=1;
}
namespace lw {
void tests(const World&,std::ostream&);
void stress(const World&,Renderer&,Settings,int,std::ostream&,const std::filesystem::path&);
Camera sampleEdit(const World&,Volume&,Scene&,Readout&,int,float);
using Clock=std::chrono::steady_clock;
double elapsed(Clock::time_point from,Clock::time_point to=Clock::now()) {
    return std::chrono::duration<double,std::milli>(to-from).count();
}
double average(const std::vector<double>& data) {
    return data.empty()?0:std::accumulate(data.begin(),data.end(),0.0)/data.size();
}
double percentile(std::vector<double> data,double q) {
    if(data.empty()) return 0;
    std::sort(data.begin(),data.end());
    return data[size_t(ceil(q*data.size()))-1];
}

struct Options {
    int width=1280,height=720,view=1,frames=0,gpu=-1;
    uint32_t seed=742;bool explicitSeed=false;
    int path=0;
    bool profile=false,aim=false,quick=false,caves=false,streamCheck=false,flightCheck=false;
    bool physicsCheck=false,pileCheck=false,demo=false;
    bool test=false,smoke=false,stationary=false,stress=false;
    int sampleEdit=0,repeat=2400;
    Settings settings;
    std::filesystem::path shot,report,csv;
    Options(int argc,wchar_t** argv) {
        for(int i=1;i<argc;++i) {
            std::wstring_view arg=argv[i];
            auto next=[&] {
                if(++i>=argc) throw std::runtime_error("Missing option value");
                return argv[i];
            };
            auto number=[&](int low,int high) {
                int n=std::stoi(next());
                if(n<low || n>high) throw std::runtime_error("Option out of range");
                return n;
            };
            if(arg==L"--width") width=number(320,7680);
            else if(arg==L"--height") height=number(240,4320);
            else if(arg==L"--seed") {seed=uint32_t(std::stoul(next()));explicitSeed=true;}
            else if(arg==L"--view-distance") settings.viewDistance=number(256,maxView);
            else if(arg==L"--gpu") gpu=number(0,20);
            else if(arg==L"--view") view=number(1,18);
            else if(arg==L"--mode") settings.mode=Mode(number(0,2));
            else if(arg==L"--quality") settings.quality=number(1,3)-1;
            else if(arg==L"--reference") settings.studs=Polygon;
            else if(arg==L"--stud-mode") settings.studs=StudMode(number(0,studModes-1));
            else if(arg==L"--stud-range") settings.studRange=number(48,maxStud);
            else if(arg==L"--brick-range") settings.brickRange=number(64,maxBrick);
            else if(arg==L"--terrain-range") settings.terrainRange=number(50,maxTerrain);
            else if(arg==L"--lod") {
                std::wstring_view value=next();
                if(value!=L"screen" && value!=L"distance")
                    throw std::runtime_error("--lod requires screen or distance");
                settings.screenLod=value==L"screen";
            }
            else if(arg==L"--no-far-detail") settings.farDetail=false;
            else if(arg==L"--no-trees") settings.trees=false;
            else if(arg==L"--density") settings.density=number(0,100);
            else if(arg==L"--tree-range") settings.treeRange=number(0,1800);
            else if(arg==L"--caves") caves=true;
            else if(arg==L"--quick") quick=true;
            else if(arg==L"--legacy") settings.legacy=true;
            else if(arg==L"--no-occlusion") settings.occlusion=false;
            else if(arg==L"--no-volume-lod") settings.volumeLod=false;
            else if(arg==L"--visibility") settings.showVisibility=true;
            else if(arg==L"--no-cull") settings.cull=false;
            else if(arg==L"--no-aa") settings.aa=1;
            else if(arg==L"--msaa") {
                settings.aa=number(1,4);
                if(settings.aa==3) throw std::runtime_error("MSAA must be 1, 2 or 4");
            }
            else if(arg==L"--tint") settings.tint=true;
            else if(arg==L"--no-hud") settings.hud=false;
            else if(arg==L"--no-vsync") settings.vsync=false;
            else if(arg==L"--cpu-studs") settings.compute=false;
            else if(arg==L"--far-scale") {
                settings.farScale=number(25,100);
                if(settings.farScale%25) throw std::runtime_error("Far scale must be 25, 50, 75 or 100");
            }
            else if(arg==L"--grid") settings.grid=number(0,7);
            else if(arg==L"--faces") settings.faces=number(0,2);
            else if(arg==L"--probe") settings.probe=number(0,3);
            else if(arg==L"--raster") settings.raster=number(1,4);
            else if(arg==L"--path") path=number(0,5);
            else if(arg==L"--profile") profile=true;
            else if(arg==L"--aim") aim=true;
            else if(arg==L"--menu") settings.menu=true;
            else if(arg==L"--fixed") stationary=true;
            else if(arg==L"--stress") stress=true;
            else if(arg==L"--repeat") repeat=number(10,2000000);
            else if(arg==L"--edit-view") sampleEdit=number(1,12);
            else if(arg==L"--flight-check") flightCheck=true;
            else if(arg==L"--stream-check") streamCheck=true;
            else if(arg==L"--tree-demo") {demo=true;explicitSeed=true;seed=742;}
            else if(arg==L"--pile-check") pileCheck=true;
            else if(arg==L"--physics-check") physicsCheck=true;
            else if(arg==L"--test") test=true;
            else if(arg==L"--smoke") smoke=true;
            else if(arg==L"--bench") frames=number(2,200000);
            else if(arg==L"--shot") shot=next();
            else if(arg==L"--report") report=next();
            else if(arg==L"--csv") csv=next();
            else throw std::runtime_error("Unknown command-line option");
        }
        settings.inspect=view==18?2:view==5;
        if((settings.raster!=1 || settings.probe) && !frames)
            throw std::runtime_error("Diagnostic raster/probe requires --bench");
        if(!csv.empty() && !frames && !stress) throw std::runtime_error("--csv requires --bench or --stress");
        if(frames || !shot.empty() || smoke) settings.vsync=false;
    }
};

struct Controls {
    bool quit=false,looking=false,grab=false,regenerate=false,loading=false;
    int view=0,drag=-1;
    bool demo=false,cutDemo=false;
    bool walking=false,stand=false,save=false,load=false,treeView=false,slow=false,announce=false,announceDetail=false;
    int action=0,confirm=0;
    bool resumeLook=false,jump=false;
    Walker walker;
    Vec wish{};
    bool carrying=false,toggleGrip=false,whole=false;
    float reachChange=0;
    void select(Tool t) {
        brush.tool=t;action=0;uiChanged=true;
    }
    void cycle(int delta) {
        select(Tool::Build);
        brush.type=uint8_t((brush.type+partCount+delta%partCount)%partCount);
        if(!incline(parts[brush.type].profile))brush.turn&=1;
    }
    Brush brush;
    POINT pointer{};
    bool uiChanged=true;
    POINT anchor{};
    float speed=24;
    Settings s;
};
LRESULT CALLBACK windowProc(HWND hwnd,UINT msg,WPARAM key,LPARAM data) {
    auto input=reinterpret_cast<Controls*>(GetWindowLongPtr(hwnd,GWLP_USERDATA));
    if(msg==WM_NCCREATE) {
        input=static_cast<Controls*>(reinterpret_cast<CREATESTRUCT*>(data)->lpCreateParams);
        SetWindowLongPtr(hwnd,GWLP_USERDATA,LONG_PTR(input));
    }
    if(!input) return DefWindowProc(hwnd,msg,key,data);
    auto& c=*input;
    auto stop=[&] {
        if(c.looking) {
            c.looking=false; ReleaseCapture(); ShowCursor(TRUE);
        }
    };
    auto look=[&] {
        if(c.looking) {stop();return;}
        if(c.drag>=0 || c.s.menu) return;
        RECT client{};GetClientRect(hwnd,&client);
        c.anchor={client.right/2,client.bottom/2};ClientToScreen(hwnd,&c.anchor);
        SetCursorPos(c.anchor.x,c.anchor.y);
        c.looking=true;SetCapture(hwnd);ShowCursor(FALSE);
    };
    auto menuToggle=[&] {
        c.uiChanged=true;c.action=c.confirm=0;c.jump=false;
        if(!c.s.menu) {
            c.resumeLook=c.looking;stop();
            c.s.menu=true;
        } else {
            if(c.drag>=0){c.drag=-1;ReleaseCapture();}
            c.s.menu=false;
            if(c.resumeLook && GetForegroundWindow()==hwnd)look();
        }
    };
    auto request=[&](int command) {
        if(!c.s.menu)menuToggle();
        c.uiChanged=true;
        if(c.confirm!=command){c.confirm=command;return;}
        if(command=='R')c.regenerate=true;
        if(command==menu::Load)c.load=true;
        if(command==menu::Exit){c.quit=true;return;}
        menuToggle();
    };
    auto toggleTool=[&] {
        if(!c.s.menu && !c.s.inspect && !c.s.freeze)
            c.select(c.brush.tool==Tool::Build?Tool::Remove:Tool::Build);
    };
    auto button=[&](int which) {
        if(c.s.menu || c.s.inspect || c.drag>=0) return;
        c.pointer={GET_X_LPARAM(data),GET_Y_LPARAM(data)};
        c.action=which;
    };
    switch(msg) {
        case WM_PAINT:
            if(c.loading) {
                PAINTSTRUCT ps{};
                auto dc=BeginPaint(hwnd,&ps);
                RECT rc{};GetClientRect(hwnd,&rc);
                SetDCBrushColor(dc,RGB(16,26,38));
                FillRect(dc,&rc,HBRUSH(GetStockObject(DC_BRUSH)));
                auto font=CreateFontW(-23,0,0,0,FW_SEMIBOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,
                                      ANTIALIASED_QUALITY,0,L"Segoe UI");
                auto prev=SelectObject(dc,font);
                SetBkMode(dc,TRANSPARENT);SetTextColor(dc,RGB(128,235,205));
                DrawTextW(dc,L"LeWorld     /     Создаём мир…",-1,&rc,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
                SelectObject(dc,prev);DeleteObject(font);EndPaint(hwnd,&ps);
                return 0;
            }
            break;
        case WM_MOVE:case WM_SIZE:
            if(c.looking && !IsIconic(hwnd)) {
                RECT r{};GetClientRect(hwnd,&r);
                c.anchor={r.right/2,r.bottom/2};ClientToScreen(hwnd,&c.anchor);
                SetCursorPos(c.anchor.x,c.anchor.y);
            }
            break;
        case WM_GETMINMAXINFO:
            reinterpret_cast<MINMAXINFO*>(data)->ptMinTrackSize={640,480};return 0;
        case WM_CLOSE: stop();c.quit=true;return 0;
        case WM_DESTROY: stop();PostQuitMessage(0);return 0;
        case WM_KILLFOCUS: case WM_CAPTURECHANGED:
            c.action=0;c.jump=false;c.uiChanged=true;c.drag=-1;
            if(GetCapture()==hwnd) ReleaseCapture();
            stop();return 0;
        case WM_RBUTTONDOWN: toggleTool();return 0;
        case WM_MBUTTONDOWN: button(3);return 0;
        case WM_LBUTTONUP:
            if(c.drag>=0){c.drag=-1;ReleaseCapture();}
            return 0;
        case WM_LBUTTONDOWN: case WM_MOUSEMOVE: {
            if(c.looking) {if(msg==WM_LBUTTONDOWN) button(1);return 0;}
            if(msg==WM_MOUSEMOVE && c.drag<0) break;
            if(!c.s.menu && !c.s.hud){button(1);return 0;}
            RECT client{};GetClientRect(hwnd,&client);
            auto panel=menu::place(client.right,client.bottom,c.s.menu);
            int x=(GET_X_LPARAM(data)-panel.x)*(c.s.menu?menu::width:menu::buttonW)/panel.w;
            int y=(GET_Y_LPARAM(data)-panel.y)*(c.s.menu?menu::height:menu::buttonH)/panel.h;
            c.uiChanged=true;
            int left=c.drag>=0?menu::sliders[c.drag].left:x>=menu::column?menu::column:menu::game;
            if(c.s.menu && (c.drag>=0 || x>=menu::game))x-=left;
            else if(c.s.menu) {
                for(auto& a:menu::play) {
                    if(x<a.x || x>=a.x+a.w || y<a.y || y>=a.y+30)continue;
                    switch(a.key) {
                    case menu::Resume:menuToggle();break;
                    case menu::Remove:c.select(Tool::Remove);menuToggle();break;
                    case menu::Build:c.select(Tool::Build);menuToggle();break;
                    case menu::Layer:c.select(Tool::Layer);menuToggle();break;
                    case menu::Save:c.save=true;menuToggle();break;
                    case menu::Load:case menu::Exit:request(a.key);break;
                    }
                    break;
                }
                return 0;
            }
            if(c.drag<0) {
                if(x<0 || y<0 || x>=(c.s.menu?menu::width-menu::column:menu::buttonW) ||
                   y>=(c.s.menu?menu::height:menu::buttonH)) {button(1);return 0;}
                if(!c.s.menu || (left==menu::column && x>=250 && y<44)){menuToggle();return 0;}
                auto actions=left==menu::game?std::span<const menu::Action>(menu::gameplay):
                                              std::span<const menu::Action>(menu::actions);
                for(auto& action:actions) {
                    if(x>=action.x && x<action.x+action.w && y>=action.y && y<action.y+30) {
                        if(action.key=='R') request('R');
                        else if(action.key==menu::Covered)c.brush.covered=!c.brush.covered;
                        else if(action.key==menu::Metrics){
                            c.s.metrics=!c.s.metrics;
                            if(c.s.metrics)c.s.hud=true;
                        }else if(action.key==menu::Walk && !c.s.inspect){
                            c.walking=!c.walking;c.stand=c.walking;
                            if(c.walking)c.resumeLook=true;
                        }
                        else if(action.key==menu::Walk)return 0;
                        else SendMessage(hwnd,WM_KEYDOWN,action.key,0);
                        return 0;
                    }
                }
                if(left==menu::game && y>=604 && y<634 && x>=16 && x<368 && (x-16)%45<37) {
                    c.view=1+(x-16)/45;return 0;
                }
                for(int j=0;j<int(std::size(menu::sliders));++j) {
                    if(menu::sliders[j].left!=left)continue;
                    if(abs(y-menu::sliders[j].y)<=16 && x>=menu::trackX-10 && x<=menu::trackEnd+10) {
                        c.drag=j;SetCapture(hwnd);break;
                    }
                }
            }
            if(c.drag>=0) {
                auto& row=menu::sliders[c.drag];
                float t=std::clamp(float(x-menu::trackX)/(menu::trackEnd-menu::trackX),0.f,1.f);
                int value=row.low+int(.5f+t*(row.high-row.low));
                if(row.field==&Settings::farScale) value=25*((value+12)/25);
                if(row.field==&Settings::treeRange && value<120) value=value<60?0:120;
                if(row.field) c.s.*row.field=value;
                else if(row.high==12)c.brush.radius=float(value);
                else c.speed=float(value);
            }
            return 0;
        }
        case WM_MOUSEWHEEL:
            c.uiChanged=true;
            if(c.s.menu || c.s.inspect || c.s.freeze)return 0;
            if(c.carrying){c.reachChange+=GET_WHEEL_DELTA_WPARAM(key)/120.f;return 0;}
            if(c.brush.tool==Tool::Layer) {
                c.brush.radius=std::clamp(c.brush.radius+GET_WHEEL_DELTA_WPARAM(key)/120.f*
                    ((key&MK_SHIFT)?5.f:1.f),1.f,12.f);
                return 0;
            }
            if(c.brush.tool==Tool::Build || c.walking) {
                c.cycle(GET_WHEEL_DELTA_WPARAM(key)>0?1:-1);return 0;
            }
            c.speed=std::clamp(c.speed*powf(1.3f,GET_WHEEL_DELTA_WPARAM(key)/120.f),.5f,360.f);
            return 0;
        case WM_SYSKEYDOWN:
            if(key!=VK_F10) break;
            [[fallthrough]];
        case WM_KEYDOWN:
            if(data&(1<<30)) break;
            if(key=='0') c.view=10;
            if(key>='1' && key<='9') {
                c.view=int(key-'0');
                if(c.view<=8 && (GetKeyState(VK_SHIFT)&0x8000)) c.view+=10;
            }
            if(GetKeyState(VK_CONTROL)&0x8000) {
                if(key=='S') {c.save=true;return 0;}
                if(key=='L') {request(menu::Load);return 0;}
                if(key=='R') {request('R');return 0;}
            }
            c.uiChanged=true;
            switch(key) {
                case VK_TAB:look();break;
                case VK_F10:
                    if(!c.s.inspect) {
                        c.s.freeze=!c.s.freeze;c.action=0;
                        if(c.s.freeze) {c.s.hud=true;c.walking=c.stand=false;}
                    }
                    break;
                case VK_F11:c.s.showVisibility=!c.s.showVisibility;c.s.hud=true;break;
                case 'L':c.s.screenLod=!c.s.screenLod;c.s.freeze=false;break;
                case 'O':c.s.occlusion=!c.s.occlusion;c.s.freeze=false;break;
                case 'F':
                    if(!c.s.inspect && !c.s.menu && !c.s.freeze) {
                        c.walking=!c.walking;c.stand=c.walking;
                        if(c.walking && !c.looking) look();
                    }
                    break;
                case VK_SPACE:if(c.walking && !c.s.menu)c.jump=true;break;
                case 'C':
                    if(!c.s.menu && !c.s.freeze && !c.s.inspect){
                        c.toggleGrip=true;c.whole=(GetKeyState(VK_SHIFT)&0x8000)!=0;
                    }
                    break;
                case 'X':toggleTool();break;
                case 'B':if(!c.s.menu)c.select(c.brush.tool==Tool::Layer?Tool::Remove:Tool::Layer);break;
                case VK_OEM_4:case VK_OEM_6:
                    if(!c.s.menu)c.cycle(key==VK_OEM_4?-1:1);
                    break;
                case VK_ESCAPE:case VK_F9:menuToggle();break;
                case VK_F1:c.s.hud=!c.s.hud;break;
                case VK_F2:c.s.mode=Mode((c.s.mode+1)%3);break;
                case VK_F3:c.s.tint=!c.s.tint;break;
                case VK_F4:c.s.cull=!c.s.cull;break;
                case VK_F5:c.s.quality=(c.s.quality+1)%3;break;
                case VK_F6:c.s.aa=c.s.aa==4?2:c.s.aa==2?1:4;break;
                case VK_F7:c.s.studs=c.s.studs==Polygon?Auto:Polygon;break;
                case VK_F8:c.s.studs=StudMode((c.s.studs+1)%studModes);break;
                case 'J':case 'K':c.s.studRange=std::clamp(c.s.studRange+(key=='K'?16:-16),48,maxStud);break;
                case 'N':case 'M':c.s.brickRange=std::clamp(c.s.brickRange+(key=='M'?16:-16),64,maxBrick);break;
                case 'U':case 'I':c.s.terrainRange=std::clamp(c.s.terrainRange+(key=='I'?10:-10),50,maxTerrain);break;
                case VK_HOME:c.s.screenLod=true;c.s.freeze=false;c.s.studRange=Settings{}.studRange;c.s.brickRange=Settings{}.brickRange;
                    c.s.viewDistance=Settings{}.viewDistance;c.s.terrainRange=100;c.s.treeRange=0;c.s.farScale=100;c.s.quality=1;c.s.studs=Auto;c.s.farDetail=true;break;
                case VK_F12:c.grab=true;break;
                case 'R':
                    if(!c.s.menu){
                        c.select(Tool::Build);
                        c.brush.turn=(c.brush.turn+1)%(incline(parts[c.brush.type].profile)?4:2);
                    }
                    break;
                case 'H':if(c.demo)c.cutDemo=true;break;
                case 'Y':c.treeView=true;break;
                case 'P':c.slow=!c.slow;c.announce=true;break;
                case 'G':c.s.farDetail=!c.s.farDetail;c.announceDetail=true;break;
                case 'T':c.s.trees=!c.s.trees;break;
                case 'V':c.s.vsync=!c.s.vsync;break;
            }
            return 0;
    }
    return DefWindowProc(hwnd,msg,key,data);
}
HWND makeWindow(int w,int h,Controls& input) {
    auto instance=GetModuleHandle(nullptr);
    WNDCLASS wc{};
    wc.hInstance=instance;wc.lpfnWndProc=windowProc;
    wc.lpszClassName=L"LeWorldPrototype";wc.hCursor=LoadCursor(nullptr,IDC_ARROW);
    if(!RegisterClass(&wc)) throw std::runtime_error("Could not register Win32 window");
    RECT rect{0,0,w,h};AdjustWindowRect(&rect,WS_OVERLAPPEDWINDOW,FALSE);
    auto hwnd=CreateWindow(wc.lpszClassName,L"LeWorld",
        WS_OVERLAPPEDWINDOW,CW_USEDEFAULT,CW_USEDEFAULT,rect.right-rect.left,rect.bottom-rect.top,
        nullptr,nullptr,instance,&input);
    if(!hwnd) throw std::runtime_error("Could not create window");
    return hwnd;
}

void move(Camera& cam,Controls& controls,float dt) {
    auto down=[](int code){return (GetAsyncKeyState(code)&0x8000)?1.f:0.f;};
    if(controls.looking) {
        POINT p; GetCursorPos(&p);
        cam.yaw+=(p.x-controls.anchor.x)*.0027f;
        cam.pitch-=(p.y-controls.anchor.y)*.0027f;
        SetCursorPos(controls.anchor.x,controls.anchor.y);
    }
    cam.yaw+=dt*1.4f*(down(VK_RIGHT)-down(VK_LEFT));
    cam.pitch=std::clamp(cam.pitch+dt*1.4f*(down(VK_UP)-down(VK_DOWN)),-1.553f,1.553f);
    auto f=cam.forward();
    float forward=down('W')-down('S'),right=down('D')-down('A');
    if(down(VK_CONTROL) && down('S')) forward=0;
    if(controls.walking) {
        float speed=(down(VK_SHIFT)?13.f:7.f)/std::max(1.f,sqrtf(forward*forward+right*right));
        controls.wish={speed*(sinf(cam.yaw)*forward+cosf(cam.yaw)*right),0,
            speed*(cosf(cam.yaw)*forward-sinf(cam.yaw)*right)};
        if(controls.jump)controls.walker.buffer=.13f;
        controls.jump=false;
        return;
    }
    float up=down('E')-down('Q');
    float distance=dt*controls.speed*(down(VK_SHIFT)?4.f:down(VK_CONTROL)?.18f:1.f);
    distance/=std::max(1.f,sqrtf(forward*forward+right*right+up*up));
    cam.eye.x+=distance*(f.x*forward+cosf(cam.yaw)*right);
    cam.eye.z+=distance*(f.z*forward-sinf(cam.yaw)*right);
    cam.eye.y+=distance*(f.y*forward+up);
}

// Only terrain synthesis runs in the worker. The immediate context, cache and
// camera change together at a frame boundary after the new map is ready.
struct Regeneration {
    std::future<World> next;
    void update(Controls& c,World& world,Renderer& renderer,Camera& cam,Readout& hud) {
        if(next.valid() && next.wait_for(std::chrono::milliseconds(0))==std::future_status::ready) {
            World ready=next.get();

            renderer.uploadWorld(ready);
            world=std::move(ready);
            cam=viewpoint(world,1,c.s.density);c.s.inspect=false;
            hud.dirty=true;
        }
        if(c.regenerate && !next.valid()) {
            uint32_t seed=std::random_device{}();
            if(seed==world.seedValue()) ++seed;
            next=std::async(std::launch::async,[seed]{return World(seed);});
            c.regenerate=false;
            hud.dirty=true;
        }
        hud.seed=world.seedValue();
        hud.generating=next.valid();
    }
};

using Window=WorldWindow<Renderer>;
using Streaming=WorldStream<Renderer>;
std::filesystem::path recentSave(uint32_t seed) {
    auto path=std::filesystem::path(std::format("LeWorld-{}.lw3",seed));
    if(std::filesystem::exists(path)) return path;
    std::filesystem::file_time_type latest=std::filesystem::file_time_type::min();
    for(auto& f:std::filesystem::directory_iterator(".")) {
        auto name=f.path().filename().wstring();
        if(!name.starts_with(L"LeWorld-") || !name.ends_with(L".lw3") || !f.is_regular_file()) continue;
        if(f.last_write_time()>latest) {latest=f.last_write_time();path=f.path();}
    }
    return path;
}

void runWindow(HWND hwnd,Controls& controls,World& initial,Renderer& renderer,Camera cam) {
    auto active=std::make_unique<Window>(std::move(initial));
    Streaming stream;
    Scene scene;
    Readout hud;
    std::vector<double> frames,cpu;
    Regeneration regeneration;
    auto sim=std::make_unique<physical::Simulation>();

    hud.seed=active->world.seedValue();hud.editing=true;
    double notice=0;
    int lastState=-1,lastForest=-1;
    auto notify=[&](std::wstring message) {hud.message=std::move(message);notice=2500;hud.dirty=true;};
    // Process initial focus/resize events before locking the mouse.
    bool initialLook=controls.walking;
    Piece demoCrown;
    if(controls.demo){
        if(!physical::demoTree(active->world,*active->volume,cam,demoCrown))throw std::runtime_error("Demo site missing");
        controls.slow=true;
        notify(L"H   Снять верхушку     ·     P   Скорость");
        notice=60000;
    }
    auto last=Clock::now(),tick=last;
    while(!controls.quit) {
        MSG msg;
        while(PeekMessage(&msg,nullptr,0,0,PM_REMOVE)) {
            TranslateMessage(&msg);DispatchMessage(&msg);
        }
        if(controls.quit) break;
        if(initialLook && !controls.looking && GetForegroundWindow()==hwnd)
            SendMessage(hwnd,WM_KEYDOWN,VK_TAB,0);
        initialLook=false;
        if(IsIconic(hwnd)) { WaitMessage();last=Clock::now();continue; }
        auto now=Clock::now();
        double dt=elapsed(last,now);last=now;
        RECT rect;GetClientRect(hwnd,&rect);
        renderer.resize(rect.right,rect.bottom);
        if(controls.regenerate || controls.load) stream.finish();
        if(controls.load && !regeneration.next.valid()) {
            auto path=recentSave(active->world.seedValue());
            Origin pos;Camera camera{};uint32_t seed=0;
            if(Volume::location(path,seed,pos,camera)) {
                auto loaded=std::make_unique<Window>(World(seed,pos));
                if(loaded->volume->load(path)) {
                    loaded->volume->rebuild();
                    renderer.uploadWorld(loaded->world);
                    sim=std::make_unique<physical::Simulation>();
                    active.swap(loaded);cam=camera;controls.s.inspect=false;
                    controls.stand=controls.walking;controls.s.freeze=false;
                    hud.seed=seed;hud.menuDirty=true;
                    notify(L"Загружено  "+path.filename().wstring());
                } else notify(L"Файл сохранения повреждён");
            } else notify(L"Сохранение не найдено");
            controls.load=false;
        }
        if(!controls.regenerate && !regeneration.next.valid() && !controls.s.inspect && !controls.s.freeze)
            stream.advance(active,cam,renderer,float(dt*.001));
        auto& world=active->world;
        auto& volume=active->volume;
        auto oldSeed=hud.seed;
        bool wasGenerating=hud.generating;
        regeneration.update(controls,world,renderer,cam,hud);
        if(controls.uiChanged || oldSeed!=hud.seed || wasGenerating!=hud.generating) {
            hud.menuDirty=true;
            hud.dirty=true;
            controls.uiChanged=false;
        }
        if(oldSeed!=hud.seed) {
            sim=std::make_unique<physical::Simulation>();
            controls.s.freeze=false;
            volume=std::make_unique<Volume>(world);
            controls.stand=controls.walking;
            controls.action=0;
        }
        if(controls.view) {
            sim->drop();
            controls.s.freeze=false;
            controls.walking=controls.stand=false;
            cam=viewpoint(world,controls.view,controls.s.trees?controls.s.density:0);
            controls.s.inspect=controls.view==18?2:controls.view==5;
            if(controls.view>=11) {
                constexpr const wchar_t* labels[]={L"Равнина",L"Луг",L"Снег",L"Дюны",L"Лесная поляна",L"Цветы",L"Скалы",L"Новые детали"};
                auto spawn=viewpoint(world,1,controls.s.trees?controls.s.density:0);
                bool missing=cam.eye.x==spawn.eye.x && cam.eye.z==spawn.eye.z;
                notify(missing?L"Рядом нет подходящего места":labels[controls.view-11]);
            }
            controls.view=0;
            hud.dirty=true;
        }
        auto begin=Clock::now();
        if(notice>0 && (notice-=dt)<=0) {hud.message.clear();hud.dirty=true;}
        auto& settings=controls.s;
        if(controls.load || settings.menu || settings.inspect) settings.freeze=false;
        if(!settings.freeze) {
            int forest=settings.trees?settings.density:0;
            volume->density(forest);sim->bind(*volume,world.origin,forest);
            if(controls.walking && lastForest!=forest)controls.stand=true;
            lastForest=forest;
            if(controls.treeView){
                sim->drop();
                controls.walking=controls.stand=settings.inspect=false;
                bool ok=physical::findTree(world,*volume,cam,forest);
                notify(ok?L"Основание дерева   ·   Начните с кроны":L"Рядом нет доступных деревьев");
                controls.treeView=false;
            }
        }
        if(controls.cutDemo && !settings.freeze && !settings.menu && !hud.generating){
            controls.cutDemo=controls.demo=false;
            // The camera may have triggered a window shift since the demo
            // opened. Source IDs are window-relative, even for the same tree.
            Camera sight{};Piece liveCrown;
            bool lifted=world.seedValue()==742 && physical::demoTree(world,*volume,sight,liveCrown) &&
                        liveCrown.index==demoCrown.index && sim->detach(liveCrown);
            notify(lifted?L"Снята деталь кроны   ·   P   Скорость":L"Откройте демонстрацию заново");
        }
        if(controls.announceDetail){
            notify(settings.farDetail?L"Дальние швы включены":L"Дальние швы выключены");
            controls.announceDetail=false;
        }
        if(controls.announce){
            notify(controls.slow?L"Физика   ×0,2":L"Физика   ×1");
            controls.announce=false;
        }
        auto file=std::format(L"LeWorld-{}.lw3",world.seedValue());
        if(controls.save) {
            notify(volume->save(file,&cam)?L"Мир сохранён   "+file:L"Не удалось сохранить мир");
            controls.save=false;
        }
        if(controls.stand) {
            controls.jump=false;
            controls.walking=controls.walker.enter(*volume,cam.eye);
            if(!controls.walking)notify(L"Нет места для персонажа");
            controls.stand=false;
        }
        scene.volume=volume.get();
        scene.preview={};
        controls.wish={};
        bool releasing=controls.toggleGrip && sim->carrying()>=0;
        if(releasing)sim->drop();
        if(GetForegroundWindow()==hwnd && !settings.menu) {
            float dtSeconds=float(std::min(dt,75.)*.001);
            // Ease extreme flight speeds as the prefetch margin runs out.
            // Keep normal walking speed independent of background work.
            if(stream.next.valid() && !controls.walking) {
                dtSeconds*=flightScale(cam.eye,settings.viewDistance);
            }
            move(cam,controls,dtSeconds);
            // Back pressure only on flights faster than synthesis. The
            // observer must never outrun the valid area of the ring buffer.
            if(!settings.inspect) {
                float safe=safeRadius(settings.viewDistance);
                cam.eye.x=std::clamp(cam.eye.x,-safe,safe);
                cam.eye.z=std::clamp(cam.eye.z,-safe,safe);
            }
            POINT mouse{};GetCursorPos(&mouse);ScreenToClient(hwnd,&mouse);
            if(controls.action) mouse=controls.pointer;
            if(controls.looking) mouse={rect.right/2,rect.bottom/2};
            auto panel=menu::place(rect.right,rect.bottom,false);
            if(!settings.freeze && !settings.inspect && PtInRect(&rect,mouse) &&
               (!settings.hud || !menu::contains(panel,mouse.x,mouse.y)) &&
               (controls.looking || !settings.hud || !menu::overHud(rect.right,rect.bottom,settings,mouse.x,mouse.y))) {
                auto& brush=controls.brush;
                auto aim=[&] {
                    scene.preview=volume->preview(cam,controls.looking?0.f:2.f*(mouse.x+.5f)/renderer.width-1.f,
                        controls.looking?0.f:1.f-2.f*(mouse.y+.5f)/renderer.height,
                        float(renderer.width)/renderer.height,brush,controls.walking,controls.walker.feet);
                    sim->inspect(scene.preview,cam.eye,brush.covered);
                    scene.preview.reticle=controls.looking;
                };
                aim();
                auto& v=scene.preview;
                if(controls.toggleGrip && !releasing && !hud.generating) {
                    if(controls.whole && v.loose<0){
                        if(!sim->liftAssembly(v,brush.covered))notify(L"Нужна доступная постройка или дерево");
                    }else if(!sim->pickUp(v))notify(v.loose>=0?L"Подойдите ближе":L"Shift+C   Взять конструкцию целиком");
                }else if(sim->carrying()>=0){
                    if(controls.action==1)sim->drop();
                }else if(v.hit.found && controls.action && !hud.generating) {
                    if(controls.action==3) {
                        auto b=v.hit.piece.b;
                        brush.type=b.type;brush.color=b.rgba;brush.turn=b.rotated;
                        controls.select(Tool::Build);
                        notify(L"Скопированы форма и цвет");
                    } else if(v.loose>=0) {
                        if(brush.tool==Tool::Build)notify(L"Мешает свободная деталь");
                        else {
                            auto d=v.ray;
                            if(std::hypot(d.x,d.z)<.05f)d=cam.forward();
                            sim->dynamics.nudge(v.loose,d);
                            notify(L"Свободная деталь отодвинута");
                        }
                    } else if(brush.tool==Tool::Layer) {
                        size_t n=sim->sphere(v.hit.point,brush.radius,brush.covered);
                        notify(n?std::format(L"Снято деталей за слой   {}",n):L"Сначала снимите детали сверху");
                    } else if(brush.tool==Tool::Remove) {
                        if(sim->detach(v.hit.piece,v.hit.normal,brush.covered)){
                            notify(std::format(L"Снято  {:.2f} г    /    Свободных тел  {}",
                                physical::grams(v.hit.piece.b.type),sim->fragments.size()));
                        } else notify(L"Сначала освободите деталь сверху");
                    } else if(!v.allowed || !sim->place(v.candidate))notify(L"Здесь недостаточно места");
                    aim();
                }
            }
        }
        controls.action=0;controls.toggleGrip=false;
        if(!settings.freeze){
            if(!settings.menu && !settings.inspect){
                physical::Motion m;
                if(controls.walking)m={&controls.walker,&cam.eye,controls.wish};
                if(sim->carrying()>=0){
                    auto ray=scene.preview.ray;
                    if(physical::dot(ray,ray)>.5f)sim->aim(cam.eye,ray,controls.reachChange);
                    scene.preview.hit={};scene.preview.sphere=false;
                }
                sim->focus(scene.preview.loose);
                auto physicsStart=Clock::now();
                sim->advance(dt*(controls.slow?.0002:.001),physical::Simulation::frameBudgetMs,m);
                hud.physicsMs=elapsed(physicsStart);
                hud.debtMs=sim->pendingSeconds()*1000.;
                hud.bodies=sim->fragments.size();
                hud.active=sim->dynamics.awake.size()-(sim->dynamics.player>=0 && !sim->dynamics.awake.empty());
                hud.chips=sim->stats.surfaceBreaks;
                float safe=safeRadius(settings.viewDistance);
                cam.eye.x=std::clamp(cam.eye.x,-safe,safe);
                cam.eye.z=std::clamp(cam.eye.z,-safe,safe);
            }
            sim->draw(scene,settings.studs!=Off);
            volume->rebuild();
        }
        controls.reachChange=0;
        hud.carrying=controls.carrying=sim->carrying()>=0;
        hud.walking=controls.walking;hud.locked=controls.looking;hud.brush=controls.brush;
        hud.confirm=controls.confirm;hud.slow=controls.slow;
        auto& target=scene.preview;
        int state=hud.carrying?4:target.loose>=0?3:!target.hit.found?0:target.allowed?1:2;
        if(state!=lastState)hud.dirty=true;
        lastState=state;
        scene.update(world,cam,controls.s,float(renderer.width)/renderer.height,float(renderer.height));
        renderer.draw(scene,cam,controls.s,hud,controls.speed);
        cpu.push_back(elapsed(begin));
        if(controls.grab) {
            renderer.save(std::format("LeWorld-{}.png",GetTickCount64()));
            controls.grab=false;
        }
        renderer.present(controls.s.vsync);
        frames.push_back(dt);
        std::rotate(hud.history.begin(),hud.history.begin()+1,hud.history.end());
        hud.history.back()=float(dt);
        if(elapsed(tick)>400) {
            hud.frame=average(frames);hud.fps=1000/hud.frame;
            hud.p95=percentile(frames,.95);hud.gpu=renderer.latestGpu;hud.cpu=average(cpu);
            hud.dirty=true;frames.clear();cpu.clear();tick=Clock::now();
            auto title=std::format(L"LeWorld   ·   Мир {}   ·   {:.0f} FPS",hud.seed,hud.fps);
            SetWindowTextW(hwnd,title.c_str());
        }
    }
}

// Short deterministic flights. The original 900-frame sweep remains path 0.
Camera flight(const World& world,int path,float t) {
    switch(path) {
    case 1:return {{-60+65*t,38+3*sinf(6*t),8+104*t},.56f-.7f*t,-.26f}; // open river valley
    case 2:return {{-310+130*t,184+20*sinf(4*t),416+65*t},1.63f-.6f*t,-.34f}; // ridges
    case 3:{
        float x=-35+18*t,z=-6+94*t;
        return {{x,world.ground(x,z)+2.35f,z},.28f+.42f*sinf(t*5),-.24f};
    }
    case 4:return {{-12+78*t,96+17*sinf(5*t),10+85*t},.42f*t,-1.57070f};
    case 5:{
        float x=460*sinf(6.283185f*t),z=-430+950*t;
        return {{x,world.ground(x,z)+35,z},12*t,-.28f+.21f*sinf(t*14)};
    }
    default:return route(world,t);
    }
}
void headless(World& world,Renderer& renderer,Options& o,std::ostream& log) {
    Scene scene;
    Readout hud;
    hud.seed=world.seedValue();
    auto settings=o.settings;
    Volume volume(world,settings.trees?settings.density:0);
    if(o.aim) {scene.volume=&volume;hud.editing=true;hud.locked=true;}
    auto render=[&](Camera cam) {
        auto before=Clock::now();
        if(o.aim) {
            scene.preview=volume.preview(cam,0,0,float(renderer.width)/renderer.height,hud.brush,false);
            scene.preview.reticle=true;
        }
        scene.update(world,cam,settings,float(renderer.width)/renderer.height,float(renderer.height));
        scene.stats.sceneMs=elapsed(before);
        renderer.draw(scene,cam,settings,hud,24);
    };
    auto start=viewpoint(world,o.view,o.settings.density);
    if(o.view>=11) log<<"Survey camera "<<start.eye.x<<" "<<start.eye.y<<" "<<start.eye.z<<" yaw "<<start.yaw<<" pitch "<<start.pitch<<"\n";
    if(o.sampleEdit==12){
        // Run the same pick, component extraction and motor as the game.
        // The resulting draw list remains valid after the fixture is gone.
        using namespace physical;
        auto base=viewpoint(world,1).eye;
        int x=int(base.x),z=int(base.z),y=int(base.y/plate)+24;
        for(Brick b:{Brick{int16_t(x-2),int16_t(z),11,0,int16_t(y),false,true,0xff293ee4},
                     Brick{int16_t(x-1),int16_t(z),9,0,int16_t(y+3),false,true,0xff1abaff}}){
            if(!volume.place(b))throw std::runtime_error("Carry fixture occupied");
        }
        Simulation sim;sim.bind(volume,world.origin,settings.trees?settings.density:0);
        start={{x-3.f,y*plate+2.5f,z-6.f},.40489f,-.315f};
        auto target=volume.preview(start,0,0,float(renderer.width)/renderer.height,{},false);
        if(!sim.liftAssembly(target,false) || sim.partTotal()!=2)throw std::runtime_error("Connected pick failed");
        start.pitch=-.48f;
        sim.aim(start.eye,start.forward());
        for(int i=0;i<120;++i)sim.advance(physical::tick);
        volume.rebuild();scene.volume=&volume;
        sim.draw(scene,settings.studs!=Off);
        hud.editing=hud.locked=hud.carrying=scene.preview.reticle=true;
        hud.active=sim.dynamics.awake.size();hud.bodies=sim.fragments.size();
        if(sim.carrying()<0 || hud.bodies!=1)throw std::runtime_error("Assembly lost");
        log<<"Connected pair held, 120 ticks OK\n";
    }else if(o.sampleEdit) start=sampleEdit(world,volume,scene,hud,o.sampleEdit,float(renderer.width)/renderer.height);
    if(o.path && o.frames && !o.stationary && !settings.inspect) start=flight(world,o.path,0);
    if(o.smoke) {
        for(int i=0;i<30;++i) {
            if(i==10) renderer.resize(960,540);
            if(i==20) renderer.resize(o.width,o.height);
            settings.studs=StudMode(i%studModes);
            settings.mode=Mode(i%3);settings.inspect=i>25;settings.aa=1u<<((i/2)%3);hud.dirty=true;
            settings.farScale=25*((i%4)+1);
            settings.menu=i%2==0;hud.menuDirty=true;
            render(settings.inspect?viewpoint(world,5):start);
            renderer.present(false);
        }
        renderer.finish();
        log<<"Swap chain, resize, HUD and all modes OK\n";
        return;
    }
    int warm=o.frames?60:8;
    for(int i=0;i<warm;++i) {render(start);renderer.present(false);}
    renderer.finish();
    renderer.gpuSamples.clear();
    renderer.profile=o.profile;
    double waitMs=0,sceneMs=0,uploadMs=0,bytes=0;
    std::vector<double> times,cpu;
    int count=o.frames?o.frames:1;
    struct Row { Stats stats; double gpu,wait; std::array<double,passCount> pass; };
    double working=0,peak=0,local=-1,studMs=0,buildMs=0;
    std::array<double,passCount> pass{},passTris{},passDraws{};
    auto sampleMemory=[&] {
        PROCESS_MEMORY_COUNTERS p{};
        if(K32GetProcessMemoryInfo(GetCurrentProcess(),&p,sizeof(p))) {
            working=std::max(working,double(p.WorkingSetSize)/1048576);
            peak=double(p.PeakWorkingSetSize)/1048576;
        }
        local=std::max(local,renderer.localMiB());
    };
    sampleMemory();
    std::vector<Row> rows;
    rows.reserve(count);times.reserve(count);cpu.reserve(count);
    renderer.gpuSamples.reserve(count);
    double tris=0,draws=0,detail=0,proxy=0;
    int generated=0,requested=0,prepared=0,restored=0;
    auto begin=Clock::now(),prev=begin;
    for(int i=0;i<count;++i) {
        auto frameStart=Clock::now();
        // Compare identical wave phases in paired screenshots and flights.
        renderer.benchmarkSeconds=o.stationary?0.f:i/60.f;
        render((o.stationary || settings.inspect || !o.frames)?start:flight(world,o.path,float(i)/(count-1)));
        cpu.push_back(elapsed(frameStart));
        auto prior=renderer.gpuSamples.size();
        auto submitted=Clock::now();
        renderer.present(false);
        auto now=Clock::now();
        times.push_back(elapsed(prev,now));prev=now;
        auto& st=scene.stats;
        renderer.addIndirectStats(st);
        waitMs+=elapsed(submitted,now);sceneMs+=st.sceneMs;uploadMs+=st.uploadMs;bytes+=st.bytes;
        bool valid=renderer.gpuSamples.size()>prior;
        if(!o.csv.empty()) rows.push_back({st,valid?renderer.latestGpu:-1.,elapsed(submitted,now),renderer.passMs});
        for(int p=0;p<passCount;++p) {
            if(valid) pass[p]+=renderer.passMs[p];
            passTris[p]+=st.passTris[p];passDraws[p]+=st.passDraws[p];
        }
        studMs+=st.studMs;buildMs+=st.buildMs;
        if(i%60==59) sampleMemory();
        requested+=st.prefetched;prepared+=st.prepared;restored+=st.restored;
        generated+=st.built;tris+=st.triangles;draws+=st.draws;
        detail+=st.detailed;proxy+=st.shells;
        if(i%20==19) {
            hud.frame=average(times);hud.fps=1000/hud.frame;hud.p95=percentile(times,.95);
            hud.cpu=average(cpu);hud.gpu=renderer.latestGpu;hud.dirty=true;
        }
        std::rotate(hud.history.begin(),hud.history.begin()+1,hud.history.end());
        hud.history.back()=float(times.back());
    }
    log<<std::format("Offscreen, serialized GPU completion, HUD {}\n",settings.hud);
    log<<std::format("{}x{}  {}  quality {}  culling {}  seed {}  frames {}  warmup {}  {}\n",
        o.width,o.height,modeName[settings.mode],settings.quality+1,settings.cull,o.seed,count,warm,
        o.stationary||settings.inspect||!o.frames?"fixed":"flight");
    log<<std::format("FPS {:.2f}  wall avg {:.3f} ms  p95 {:.3f}  p99 {:.3f}  max {:.3f}  over 16.67 ms {}/{}\n",
        count*1000/elapsed(begin,prev),average(times),percentile(times,.95),percentile(times,.99),
        *std::max_element(times.begin(),times.end()),std::count_if(times.begin(),times.end(),[](double ms){return ms>1000./60;}),count);
    log<<std::format("CPU submit avg {:.3f} ms  p95 {:.3f}  GPU avg {:.3f} ms  p95 {:.3f}  samples {}\n",
        average(cpu),percentile(cpu,.95),average(renderer.gpuSamples),percentile(renderer.gpuSamples,.95),renderer.gpuSamples.size());
    if(!renderer.gpuSamples.empty())
        log<<std::format("GPU p99 {:.3f} ms  max {:.3f} ms\n",percentile(renderer.gpuSamples,.99),
            *std::max_element(renderer.gpuSamples.begin(),renderer.gpuSamples.end()));
    log<<std::format("Mean draws {:.1f}  triangles {:.0f}  detailed {:.0f}  proxy {:.0f}  new chunks {}\n",
        draws/count,tris/count,detail/count,proxy/count,generated);
    log<<std::format("Ground jobs {}  ready on arrival {}  synchronous {}  restored from cache {}\n",
        requested,prepared,generated-prepared,restored);
    log<<std::format("View {}  stud-mode {}  ranges {} {} {}%  CPU stud list {:.3f} ms  CPU chunks {:.3f} ms\n",
        o.view,studName[settings.studs],settings.studRange,settings.brickRange,settings.terrainRange,
        studMs/count,buildMs/count);
    log<<std::format("RAM sampled WS max {:.1f} MiB  process peak {:.1f} MiB  DXGI local sampled max {:.1f} MiB (-1 unavailable)\n",
        working,peak,local);
    for(int p=0;p<passCount;++p)
        log<<std::format("{:<12} GPU {:6.3f} ms  triangles {:8.0f}  draws {:.2f}\n",
            passName[p],pass[p]/std::max<size_t>(1,renderer.gpuSamples.size()),passTris[p]/count,passDraws[p]/count);
    log<<std::format("Path {}  CPU scene {:.4f}  upload {:.4f}  dynamic {:.0f} bytes  finish {:.4f} ms\n",
        o.path,sceneMs/count,uploadMs/count,bytes/count,waitMs/count);
    log<<std::format("Faces {}  grid {}  compute {}  probe {}  raster divisor {}\n",
        settings.faces,settings.grid,settings.compute,settings.probe,settings.raster);
    log<<"Trees "<<settings.trees<<" density "<<settings.density<<"% range "<<settings.structureLimit()
       <<" last frame (real/medium/far) "<<scene.stats.treeCounts[0]<<"/"<<scene.stats.treeCounts[1]<<"/"<<scene.stats.treeCounts[2]<<"\n";
    const auto& snapshot=scene.stats;
    log<<"LOD "<<(settings.adaptive()?"screen":"distance")<<" | pages tested "<<snapshot.visited<<"\n";
    log<<"Pages "<<snapshot.tilesVisible<<" | hidden "<<snapshot.hidden<<" | frustum "<<snapshot.rejected
       <<" | sealed "<<snapshot.sealed<<" | edited "<<snapshot.submittedBoxes<<"/"<<snapshot.sourceBoxes
       <<" | mesh bytes "<<snapshot.editBytes<<" | L0..4";
    for(int n:snapshot.bodies) log<<" "<<n;
    log<<"\n";
    log<<"Far resolution "<<settings.farScale<<"%\n";
    if(o.profile) for(int p=0;p<=Sky;++p)
        log<<std::format("Counters {} VS {:.0f} PS {:.0f} passed {:.0f}\n",passName[p],
            double(renderer.vs[p])/count,double(renderer.ps[p])/count,double(renderer.covered[p])/count);
    if(!o.csv.empty()) {
        std::ofstream output(o.csv);
        output<<"frame,wall_ms,cpu_submit_ms,gpu_ms,draws,triangles,detail,proxy,tiles,cache,new_chunks,cpu_studs_ms,cpu_chunks_ms,scene_ms,upload_ms,upload_bytes,finish_ms";
        for(auto name:passName) output<<','<<name<<"_ms,"<<name<<"_tris,"<<name<<"_draws";
        output<<'\n';
        for(size_t i=0;i<rows.size();++i) {
            const auto& s=rows[i].stats;
            output<<std::format("{},{:.4f},{:.4f},{:.4f},{},{},{},{},{},{},{}",i,times[i],
                cpu[i],rows[i].gpu,s.draws,s.triangles,s.detailed,s.shells,s.tilesVisible,s.cached,s.built);
            output<<std::format(",{:.4f},{:.4f}",s.studMs,s.buildMs);
            output<<std::format(",{:.4f},{:.4f},{},{:.4f}",s.sceneMs,s.uploadMs,s.bytes,rows[i].wait);
            for(int j=0;j<passCount;++j) output<<std::format(",{:.5f},{},{}",
                rows[i].gpu<0?-1.:rows[i].pass[j],s.passTris[j],s.passDraws[j]);
            output<<'\n';
        }
        output.close();
        if(!output) throw std::runtime_error("Cannot write benchmark CSV");
    }
    if(!o.shot.empty()) renderer.save(o.shot);
}
// Short repeatable workload. Reuse one world and measure the same cameras
// before and after the cuts. Separate first sight from warm-cache costs.
void caveCheck(const World& world,Renderer& renderer,Settings settings,std::ostream& log) {
    Volume volume(world,settings.trees?settings.density:0);
    Scene scene;scene.volume=&volume;
    Readout hud;
    settings.hud=settings.vsync=false;
    const float aspect=float(renderer.width)/renderer.height;
    log<<renderer.width<<"x"<<renderer.height<<" seed "<<world.seedValue()<<"\n";
    auto sample=[&](const char* name,Camera camera) {
        double cpu=0,gpu=0,sceneMs=0,upload=0,body=0,stud=0,grid=0;
        int n=0,warm=0;
        auto& st=scene.stats;
        do {
            auto start=Clock::now();
            scene.update(world,camera,settings,aspect,float(renderer.height));
            auto prepare=elapsed(start);
            auto count=renderer.gpuSamples.size();
            renderer.draw(scene,camera,settings,hud,24);
            double cost=elapsed(start);
            renderer.present(false);
            renderer.addIndirectStats(st);
            if(!warm) log<<name<<std::format(" cold CPU {:.2f} GPU {:.2f} boxes {} mesh bytes {}\n",
                cost,renderer.latestGpu,st.submittedBoxes,st.editBytes)<<std::flush;
            if(++warm<=3 || count==renderer.gpuSamples.size()) continue;
            cpu+=cost;gpu+=renderer.latestGpu;sceneMs+=prepare;upload+=st.uploadMs;
            auto& pass=renderer.passMs;
            body+=pass[Bodies];stud+=pass[PolygonStuds]+pass[RayStuds]+pass[CullStuds];
            for(int j=Terrain0;j<Composite;++j) grid+=pass[j];
            ++n;
        } while(n<6 && warm<24);
        if(!n) throw std::runtime_error("No settled cave samples");
        log<<name<<std::format(" warm {} CPU {:.2f} (scene {:.2f} upload {:.2f}) GPU {:.2f} (body {:.2f} studs {:.2f} grid {:.2f}) draws {} body draws {} tris {} boxes {}/{} bands {} L0..4 {} {} {} {} {} bytes {} mesh bytes {}\n",
            warm-n,cpu/n,sceneMs/n,upload/n,gpu/n,body/n,stud/n,grid/n,st.draws,st.passDraws[Bodies],
            st.triangles,st.submittedBoxes,st.sourceBoxes,scene.edited.size(),st.bodies[0],st.bodies[1],
            st.bodies[2],st.bodies[3],st.bodies[4],st.bytes,st.editBytes)<<std::flush;
    };
    Camera low={{-25,world.ground(-25,-310)+46,-310},.08f,-.175f};
    Camera high={{0,475,-510},0,-.725f};
    // Rotate away for long enough to cross both of the original eviction
    // thresholds. Compare the first frame back with the settled view.
    auto turn=[&](const char* name,Camera camera) {
        auto away=camera;away.yaw+=3.14159265f;
        auto expected=scene.stats.bodies;
        auto map=scene.pageMap;
        for(int i=0;i<96;++i) {
            scene.update(world,away,settings,aspect,float(renderer.height));
            renderer.draw(scene,away,settings,hud,24);
            renderer.present(false);
        }
        auto t=Clock::now();
        scene.update(world,camera,settings,aspect,float(renderer.height));
        auto& st=scene.stats;
        renderer.draw(scene,camera,settings,hud,24);
        auto cpu=elapsed(t);
        renderer.present(false);
        renderer.addIndirectStats(st);
        bool same=map==scene.pageMap && expected==st.bodies;
        log<<name<<std::format(" turn 180 CPU {:.2f} GPU {:.2f} first tris {} boxes {} L0 {} mesh bytes {} same LOD {}\n",
             cpu,renderer.latestGpu,st.triangles,st.submittedBoxes,st.bodies[0],st.editBytes,same)<<std::flush;
        if(!same) throw std::runtime_error("LOD changed while the camera was facing away");
    };
    sample("clean",low);
    turn("clean",low);
    auto dig=[&](bool deep) {
        size_t removed=0;
        for(int z=-280;z<=280;z+=80) for(int x=-280;x<=280;x+=80) {
            float y=deep?-89.f:world.ground(float(x),float(z))-14;
            removed+=volume.sphere({x+.5f,y,z+.5f},deep?30.f:38.f);
        }
        volume.rebuild();
        log<<"removed "<<removed<<" parts, rebuild CPU ms "<<volume.stats().buildMs<<"\n";
    };
    dig(false);
    sample("64-open",low);
    dig(true);
    sample("128-mixed",low);
    sample("128-aerial",high);
    turn("128-aerial",high);
    sample("underground",{{40.5f,-89.f,40.5f},0,0});
}
void streamCheck(World& world,Renderer& renderer,Settings settings,std::ostream& log) {
    auto state=std::make_unique<Window>(std::move(world));
    Streaming stream;
    Scene scene;
    Readout hud;
    settings.hud=false;
    Camera cam{{0,183,0},.52f,-.41f};
    auto frame=[&]{
        scene.volume=state->volume.get();
        scene.update(state->world,cam,settings,float(renderer.width)/renderer.height,float(renderer.height));
        renderer.draw(scene,cam,settings,hud,24);renderer.finish();
    };
    for(int i=0;i<5;++i) frame();
    auto origin=state->world.origin;
    std::vector<double> times;
    log<<"Streaming benchmark, serialized GPU, "<<renderer.width<<"x"<<renderer.height<<"\n";
    for(auto stepTo:{Origin{192,0},Origin{0,-192},Origin{-192,192}}) {
        auto before=state->world.origin;
        cam.eye.x=float(stepTo.x);cam.eye.z=float(stepTo.z);
        auto start=Clock::now();
        int n=0;
        for(;;) {
            auto t=Clock::now();
            stream.advance(state,cam,renderer);
            auto submitted=elapsed(t);
            if(!n && before==origin) {
                state->volume->place(Brick{0,0,firstSlope,3,800,false,true,0xff3299cc});
                state->volume->rebuild();
            }
            frame();++n;
            auto time=elapsed(t);times.push_back(time);
            auto after=state->world.origin;
            if(after!=before) {
                if(after.x+int(cam.eye.x)!=before.x+stepTo.x || after.z+int(cam.eye.z)!=before.z+stepTo.z)
                    throw std::runtime_error("Camera jump across origin");
                log<<std::format("Shift {},{} in {:.1f} ms while rendering {} frames; publish CPU {:.2f} ms, frame {:.2f} ms\n",
                                 after.x-before.x,after.z-before.z,elapsed(start),n,submitted,time)<<std::flush;
                break;
            }
            if(elapsed(start)>60000) throw std::runtime_error("Prefetch timeout");
        }
    }
    PROCESS_MEMORY_COUNTERS p{};
    K32GetProcessMemoryInfo(GetCurrentProcess(),&p,sizeof(p));
    if(state->world.origin!=origin || state->volume->stats().built!=1) throw std::runtime_error("In-flight edit lost");
    log<<std::format("Returned to origin, live edit preserved; frame median {:.2f} p95 {:.2f} ms, peak WS {:.1f} MiB, local GPU {:.1f} MiB\n",
        percentile(times,.5),percentile(times,.95),p.PeakWorkingSetSize/1048576.,renderer.localMiB());
}
// A timed sprint, distinct from the three forced transfers in --stream-check.
// Drive the same predictor and protection with measured, capped frame deltas.
void flightCheck(World& world,Renderer& renderer,Settings settings,std::ostream& log) {
    auto state=std::make_unique<Window>(std::move(world));
    Streaming stream;
    Scene scene;
    Readout hud;
    settings.hud=false;
    Camera cam{{0,183,0},1.57079633f,-.41f};
    auto frame=[&] {
        scene.volume=state->volume.get();
        scene.update(state->world,cam,settings,float(renderer.width)/renderer.height,float(renderer.height));
        renderer.draw(scene,cam,settings,hud,360);
        renderer.finish();
    };
    for(int i=0;i<5;++i) frame();
    auto origin=state->world.origin;
    const float safe=safeRadius(settings.viewDistance);
    constexpr float speed=1440.f,goal=3200.f;
    float distance=0;
    int count=0,stops=0,shifts=0;
    double limitedMs=0,stoppedMs=0,longest=0,episode=0;
    auto start=Clock::now(),last=start;
    while(distance<goal) {
        auto t=Clock::now();
        auto dt=elapsed(last,t);last=t;
        auto before=state->world.origin;
        stream.advance(state,cam,renderer,float(dt*.001));
        auto current=state->world.origin;
        if(current!=before) ++shifts;
        if(fabsf(float(current.x-origin.x)+cam.eye.x-distance)>.02f)
            throw std::runtime_error("Flight position discontinuity");
        float scale=stream.next.valid()?flightScale(cam.eye,settings.viewDistance):1.f;
        float old=cam.eye.x;
        cam.eye.x=std::clamp(old+speed*float(std::min(dt,75.)*.001)*scale,-safe,safe);
        distance=float(current.x-origin.x)+cam.eye.x;
        frame();
        double wall=elapsed(t);
        if(scale<1) limitedMs+=wall;
        if(old==safe && cam.eye.x==old) {
            if(!episode) ++stops;
            episode+=wall;stoppedMs+=wall;longest=std::max(longest,episode);
        } else episode=0;
        ++count;
        if(elapsed(start)>180000) throw std::runtime_error("Flight timed out");
    }
    log<<std::format("Flight +X, serialized D3D11, view {}, speed {}, distance {:.1f}, elapsed {:.1f} ms, frames {}, shifts {}, limited {:.1f} ms (including stops), stops {}, stopped {:.1f} ms, longest {:.1f} ms\n",
                     settings.viewDistance,speed,distance,elapsed(start),count,shifts,limitedMs,stops,stoppedMs,longest);
    stream.finish();
}
int run(Options& o,std::ostream& log) {
    auto t=Clock::now();
    if(!o.explicitSeed && !(o.pileCheck || o.physicsCheck || o.test || o.streamCheck || o.flightCheck || o.caves || o.quick || o.frames || !o.shot.empty() || o.stress || o.smoke))
        o.seed=std::random_device{}();
    log<<"LeWorld x64 | seed "<<o.seed<<" | startup\n"<<std::flush;
#ifdef _MSC_VER
    int cpu[4]{};
    __cpuidex(cpu,7,0);
    if(!(cpu[1]&(1<<5)))throw std::runtime_error("Entasis needs a CPU with AVX2.");
    // Delay import so an incomplete ZIP extraction has an actionable error.
    wchar_t exe[32768]{};
    GetModuleFileNameW(nullptr,exe,DWORD(std::size(exe)));
    auto dll=std::filesystem::path(exe).parent_path()/L"entasis.dll";
    if(!LoadLibraryW(dll.c_str()))
        throw std::runtime_error("Extract the entire archive. Place entasis.dll next to LeWorld.exe.");
    if(entasis_abi_version()!=ENTASIS_ABI_VERSION)throw std::runtime_error("Wrong entasis.dll version.");
#endif
    bool offline=o.streamCheck || o.flightCheck || o.caves || o.quick || o.frames || !o.shot.empty() || o.stress;
    Controls controls;controls.s=o.settings;controls.demo=o.demo;
    if(!offline && !o.smoke) {
        RECT work{},frame{};
        AdjustWindowRect(&frame,WS_OVERLAPPEDWINDOW,FALSE);
        if(SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0)) {
            o.width=std::min(o.width,int(work.right-work.left-frame.right+frame.left));
            o.height=std::min(o.height,int(work.bottom-work.top-frame.bottom+frame.top));
        }
    }
    HWND hwnd=(offline && !o.smoke) || o.pileCheck || o.physicsCheck || o.test?nullptr:makeWindow(o.width,o.height,controls);
    if(hwnd && !o.smoke) {
        controls.loading=true;
        ShowWindow(hwnd,SW_SHOWNORMAL);
        InvalidateRect(hwnd,nullptr,FALSE);UpdateWindow(hwnd);
    }
    World world(o.seed);
    log<<std::format("Window {} x {} studs generated in {:.1f} ms\n",span,span,elapsed(t))<<std::flush;
    if(o.pileCheck){physical::pileCheck(world,log);return 0;}
    if(o.physicsCheck){physical::checks(world,log);return 0;}
    if(o.test) { tests(world,log);testVolume(world,log);return 0; }
    controls.loading=false;
    Renderer renderer(hwnd,o.width,o.height,world,o.gpu,o.settings.probe,o.settings.aa);
    log<<"D3D11   "<<renderer.adapter<<"   AA "<<renderer.sampleCount()<<"x\n"<<std::flush;
    if(o.flightCheck) {flightCheck(world,renderer,o.settings,log);return 0;}
    if(o.streamCheck) {streamCheck(world,renderer,o.settings,log);return 0;}
    if(o.caves) {caveCheck(world,renderer,o.settings,log);return 0;}
    if(o.quick) {
        Readout hud;
        size_t previous=0;
        quickCheck(world,o.width,o.height,o.settings.compute,log,
            [&](Scene& scene,const Camera& cam,const Settings& settings){
                previous=renderer.gpuSamples.size();renderer.draw(scene,cam,settings,hud,24);
            },[&](Scene& scene){
                renderer.present(false);renderer.addIndirectStats(scene.stats);
                return renderer.gpuSamples.size()>previous?renderer.latestGpu:-1.;
            });
        return 0;
    }
    if(o.smoke) {
        auto initial=world.seedValue();
        Readout hud;
        Regeneration regeneration;
        auto cam=viewpoint(world,1);
        controls.s=Settings{};
        for(int key:{int('J'),int('N'),int('U'),int('G'),VK_F8}) SendMessage(hwnd,WM_KEYDOWN,key,0);
        if(controls.s.studRange!=128 || controls.s.brickRange!=144 || controls.s.terrainRange!=90 ||
           controls.s.farDetail || controls.s.studs!=Analytic) throw std::runtime_error("LOD keys failed");
        SendMessage(hwnd,WM_KEYDOWN,VK_HOME,0);
        if(!controls.s.farDetail)throw std::runtime_error("Detail reset failed");
        for(unsigned n:{2u,1u,4u}) {
            SendMessage(hwnd,WM_KEYDOWN,VK_F6,0);
            if(controls.s.aa!=n) throw std::runtime_error("MSAA cycle failed");
        }
        controls.s.menu=true;
        auto rect=menu::place(o.width,o.height,true);
        int sx=rect.x+(menu::column+menu::trackX+(menu::trackEnd-menu::trackX)/3)*rect.w/menu::width;
        int sy=rect.y+192*rect.h/menu::height;
        SendMessage(hwnd,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(sx,sy));
        SendMessage(hwnd,WM_LBUTTONUP,0,MAKELPARAM(sx,sy));
        static_assert(menu::sliders[0].high==maxStud && menu::sliders[1].high==maxBrick);
        if(controls.s.farScale!=50) throw std::runtime_error("Far resolution slider failed");
        auto click=[&](int x,int y,int left=menu::game) {
            auto pos=MAKELPARAM(rect.x+(left+x)*rect.w/menu::width,rect.y+y*rect.h/menu::height);
            SendMessage(hwnd,WM_LBUTTONDOWN,MK_LBUTTON,pos);
            SendMessage(hwnd,WM_LBUTTONUP,0,pos);
        };
        click(140,626,menu::column);
        if(controls.s.screenLod) throw std::runtime_error("Distance LOD menu");
        SendMessage(hwnd,WM_KEYDOWN,'L',0);
        if(!controls.s.screenLod) throw std::runtime_error("Screen LOD key");
        click(90,244);click(90,435);click(menu::trackEnd+3,284);
        if(!controls.brush.covered || controls.s.metrics || controls.brush.radius!=12)
            throw std::runtime_error("Game checkboxes and radius");
        click(90,244);click(90,435);controls.brush.radius=5;
        if(controls.brush.covered || !controls.s.metrics)throw std::runtime_error("Game toggle reset");
        click(menu::trackEnd+3,264,menu::column);
        if(controls.s.viewDistance!=maxView)throw std::runtime_error("Skyline distance");
        log<<"Game column, covered removal, HUD and horizon slider OK\n";
        click(90,510);
        if(controls.s.trees) throw std::runtime_error("Tree toggle");
        click(90,510);click(270,664);
        click(menu::trackX-3,550);click(menu::trackEnd+3,228,menu::column);
        if(!controls.s.trees || controls.view!=9 || controls.s.density!=0 || controls.s.treeRange!=localRange)
            throw std::runtime_error("Tree controls");
        log<<"Tree toggle, camera, density and range OK\n";
        SendMessage(hwnd,WM_KEYDOWN,VK_HOME,0);
        if(!controls.s.farDetail)throw std::runtime_error("Detail reset failed");
        if(controls.s.farScale!=100) throw std::runtime_error("Far resolution reset failed");
        controls.s.menu=false;
        log<<"Far resolution slider and reset OK\n";
        log<<"MSAA cycle OK\n";
        log<<"LOD controls OK\n";
        for(auto [msg,expected]:{std::pair{WM_LBUTTONDOWN,1},std::pair{WM_MBUTTONDOWN,3}}) {
            SendMessage(hwnd,msg,0,MAKELPARAM(o.width/2,o.height/2));
            if(controls.action!=expected) throw std::runtime_error("Mouse action");
        }
        SendMessage(hwnd,WM_RBUTTONDOWN,0,0);
        if(controls.brush.tool!=Tool::Build || controls.action)throw std::runtime_error("Mode toggle edited world");
        SendMessage(hwnd,WM_KEYDOWN,'X',0);
        if(controls.brush.tool!=Tool::Remove)throw std::runtime_error("Mode shortcut");
        SendMessage(hwnd,WM_KEYDOWN,VK_ESCAPE,0);
        if(!controls.s.menu || controls.quit)throw std::runtime_error("Esc menu");
        SendMessage(hwnd,WM_KEYDOWN,VK_ESCAPE,0);
        SendMessage(hwnd,WM_KEYDOWN,'B',0);
        SendMessage(hwnd,WM_MOUSEWHEEL,MAKEWPARAM(0,WHEEL_DELTA),0);
        if(controls.brush.tool!=Tool::Layer || controls.brush.radius!=6) throw std::runtime_error("Brush controls");
        SendMessage(hwnd,WM_KEYDOWN,'B',0);
        controls.action=0;
        log<<"Mouse, separate tools, Esc, layer brush and wheel OK\n";
        SendMessage(hwnd,WM_KEYDOWN,'R',0);
        if(!controls.brush.turn || controls.regenerate) throw std::runtime_error("Rotate binding");
        controls.regenerate=true;
        regeneration.update(controls,world,renderer,cam,hud);
        if(!hud.generating) throw std::runtime_error("R did not start worker");
        regeneration.next.wait();
        regeneration.update(controls,world,renderer,cam,hud);
        if(hud.generating || world.seedValue()==initial) throw std::runtime_error("R failed to change seed");
        log<<"Rotation key, world regeneration and GPU upload OK: "<<initial<<" -> "<<world.seedValue()<<'\n';
    }
    if(o.stress) stress(world,renderer,o.settings,o.repeat,log,o.csv);
    else if(offline || o.smoke) headless(world,renderer,o,log);
    else {
        controls.walking=controls.stand=!o.demo && o.view==1;
        log<<"Interactive window ready"<<std::endl;
        runWindow(hwnd,controls,world,renderer,viewpoint(world,o.view,o.settings.density));
        log<<"Closed normally"<<std::endl;
    }
    if(hwnd) DestroyWindow(hwnd);
    return 0;
}
} // namespace lw

int wmain(int argc,wchar_t** argv) {
    SetProcessDPIAware();
    CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    std::ofstream log;
    try {
        lw::Options o(argc,argv);
        if(!o.report.empty()) {
            log.open(o.report);
            if(!log) throw std::runtime_error("Cannot open report");
        } else log.open("LeWorld.log");
        int result=lw::run(o,log);
        CoUninitialize();
        return result;
    } catch(const std::exception& e) {
        if(log) log<<"ERROR: "<<e.what()<<'\n';
        if(argc==1 || !log.is_open() || (argc==2 && std::wstring_view(argv[1])==L"--tree-demo")) {
            std::wstring reason(1+std::strlen(e.what()),L'\0');
            MultiByteToWideChar(CP_UTF8,0,e.what(),-1,reason.data(),int(reason.size()));
            MessageBoxW(nullptr,reason.c_str(),L"LeWorld  ·  Ошибка запуска или игры",MB_ICONERROR);
        }
        return 1;
    }
}
