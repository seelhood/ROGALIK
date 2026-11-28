// ROGALIK - 2D roguelike on C++ / SDL2
// Assets are cropped from the reference sheet (photo_2026-11-28_09-01-22.jpg)
// and stored as chroma-keyed PNGs in ./assets/

#include <SDL.h>
#include <SDL_image.h>
#include <SDL_ttf.h>
#include <vector>
#include <string>
#include <random>
#include <cmath>
#include <cstdio>
#include <ctime>

// ------------------------------------------------------------------ constants
const int SCREEN_W = 1280, SCREEN_H = 720;
const int MAP_W = 48, MAP_H = 32, TILE = 32;
const int VIEW_W = SCREEN_W / TILE + 2, VIEW_H = SCREEN_H / TILE + 2;

enum T { T_FLOOR = 0, T_WALL = 1 };

struct Sprite {
    SDL_Texture* tex = nullptr;
    int w = 0, h = 0;
};

struct Entity {
    float x, y;        // pixel position (center-ish, top-left for draw)
    int hp, maxhp;
    int type;          // index into enemy sprites
    float cd;          // attack cooldown
    float hurtT;       // flash timer
    bool alive;
};

struct Drop {
    float x, y;
    int kind;          // 0 coin, 1 potion
    bool taken;
};

struct Chest { int tx, ty; bool opened; };
struct Shrine { int tx, ty; bool used; };

// ------------------------------------------------------------------- globals
SDL_Renderer* gRen = nullptr;
SDL_Window*   gWin = nullptr;
std::mt19937  gRng((unsigned)time(nullptr));

Sprite spPlayer, spWalk[2], spAtk[2];
Sprite spEnemy[4];
Sprite spFloor, spWall, spChest, spShrine, spPortal;
Sprite spHeartF, spHeartE, spCoin, spPotion, spSkull;
Sprite spSheet;                       // original asset photo (for "cut from sheet" fallback)
TTF_Font* fontBig = nullptr;
TTF_Font* fontSmall = nullptr;

// --------------------------------------------------------------------- game
int  map[MAP_H][MAP_W];
bool explored[MAP_H][MAP_W];
std::vector<Entity> enemies;
std::vector<Drop>   drops;
std::vector<Chest>  chests;
std::vector<Shrine> shrines;

struct Player {
    float x, y;
    int   hp, maxhp;
    int   coins;
    int   level;      // roguelike depth
    float atkT;       // attack animation timer
    float hurtT;
    int   combo;
    float faceX, faceY; // attack direction
} plr;

int  portalTX = 0, portalTY = 0;
float camX = 0, camY = 0;
bool running = true;
enum State { S_MENU, S_PLAY, S_DEAD, S_WINMSG } state = S_MENU;
float msgT = 0; std::string msg;
Uint64 ticksLast = 0;

// ------------------------------------------------------------------ helpers
Sprite loadTex(const char* path, SDL_Renderer* ren) {
    Sprite s;
    SDL_Surface* surf = IMG_Load(path);
    if (!surf) return s;
    // chroma key: magenta -> transparent
    Uint32 key = SDL_MapRGB(surf->format, 255, 0, 255);
    SDL_SetColorKey(surf, SDL_TRUE, key);
    s.tex = SDL_CreateTextureFromSurface(ren, surf);
    s.w = surf->w; s.h = surf->h;
    SDL_FreeSurface(surf);
    return s;
}

void drawSpr(const Sprite& s, float dx, float dy, float scale = 1.0f,
             double ang = 0.0, SDL_BlendMode bm = SDL_BLENDMODE_NONE,
             int alpha = 255, bool flip = false)
{
    if (!s.tex) return;
    SDL_Rect r;
    r.w = (int)(s.w * scale); r.h = (int)(s.h * scale);
    r.x = (int)(dx - r.w / 2); r.y = (int)(dy - r.h / 2);
    SDL_Color c = {255,255,255,(Uint8)alpha};
    SDL_SetTextureColorMod(s.tex, c.r, c.g, c.b);
    SDL_SetTextureAlphaMod(s.tex, (Uint8)alpha);
    SDL_SetTextureBlendMode(s.tex, bm);
    SDL_RendererFlip f = flip ? SDL_FLIP_HORIZONTAL : SDL_FLIP_NONE;
    SDL_RenderCopyEx(gRen, s.tex, nullptr, &r, ang, nullptr, f);
}

// draw a sub-rect of the raw sheet (fallback when pre-cropped file missing)
void drawSheetCut(int sx, int sy, int sw, int sh, float dx, float dy, float scale) {
    if (!spSheet.tex) return;
    SDL_Rect src = {sx, sy, sw, sh};
    SDL_Rect dst;
    dst.w = (int)(sw * scale); dst.h = (int)(sh * scale);
    dst.x = (int)(dx - dst.w/2); dst.y = (int)(dy - dst.h/2);
    SDL_RenderCopy(gRen, spSheet.tex, &src, &dst);
}

void text(const char* str, TTF_Font* f, int x, int y, SDL_Color col, bool center=false) {
    SDL_Surface* s = TTF_RenderUTF8_Blended(f, str, col);
    if (!s) return;
    SDL_Texture* t = SDL_CreateTextureFromSurface(gRen, s);
    SDL_Rect r; r.w = s->w; r.h = s->h;
    r.x = center ? x - s->w/2 : x; r.y = y;
    SDL_RenderCopy(gRen, t, nullptr, &r);
    SDL_DestroyTexture(t); SDL_FreeSurface(s);
}

float dist(float ax,float ay,float bx,float by){ return std::hypot(ax-bx, ay-by); }

// --------------------------------------------------------------- generation
void carveRoom(int x,int y,int w,int h){
    for(int j=y;j<y+h && j<MAP_H-1;j++)
        for(int i=x;i<x+w && i<MAP_W-1;i++)
            if(i>0&&j>0) map[j][i]=T_FLOOR;
}

struct Room { int x,y,w,h; };

void genLevel(int level) {
    for(int j=0;j<MAP_H;j++) for(int i=0;i<MAP_W;i++) map[j][i]=T_WALL;
    enemies.clear(); drops.clear(); chests.clear(); shrines.clear();
    for(int j=0;j<MAP_H;j++) for(int i=0;i<MAP_W;i++) explored[j][i]=false;

    std::vector<Room> rooms;
    int nRooms = 7 + level; if(nRooms>14) nRooms=14;
    std::uniform_int_distribution<int> rx(1, MAP_W-14), ry(1, MAP_H-10),
                                        rw(6,12), rh(5,9);
    for(int k=0;k<nRooms*6 && (int)rooms.size()<nRooms;k++){
        Room r{rx(gRng), ry(gRng), rw(gRng), rh(gRng)};
        // overlap check
        bool ok=true;
        for(auto&o:rooms)
            if(!(r.x+r.w+2<=o.x || o.x+o.w+2<=r.x || r.y+r.h+2<=o.y || o.y+o.h+2<=r.y)) ok=false;
        if(!ok) continue;
        rooms.push_back(r);
        carveRoom(r.x,r.y,r.w,r.h);
    }
    // corridors
    for(size_t i=1;i<rooms.size();i++){
        int ax=rooms[i-1].x+rooms[i-1].w/2, ay=rooms[i-1].y+rooms[i-1].h/2;
        int bx=rooms[i].x+rooms[i].w/2,     by=rooms[i].y+rooms[i].h/2;
        for(int x=ax;x!=bx;x+= x<bx?1:-1) if(x>0&&x<MAP_W-1) map[ay][x]=T_FLOOR;
        for(int y=ay;y!=by;y+= y<by?1:-1) if(y>0&&y<MAP_H-1) map[y][bx]=T_FLOOR;
    }

    // player start in first room
    if(rooms.empty()) rooms.push_back({2,2,10,8}), carveRoom(2,2,10,8);
    int cx=rooms.front().x+rooms.front().w/2, cy=rooms.front().y+rooms.front().h/2;
    plr.x=cx*TILE+2; plr.y=cy*TILE+2;

    // portal in farthest room
    Room* far=&rooms.back();
    int best=-1;
    for(auto&r:rooms){ int d=(r.x-cx)*(r.x-cx)+(r.y-cy)*(r.y-cy); if(d>best){best=d;far=&r;} }
    portalTX=far->x+far->w/2; portalTY=far->y+far->h/2;

    // populate
    std::uniform_int_distribution<int> pick(0,3);
    int ecount = 6 + level*3; if(ecount>28) ecount=28;
    for(int k=0;k<ecount;k++){
        Room&r = rooms[1+ (int)(std::uniform_int_distribution<int>(0,(int)rooms.size()-2)(gRng))%std::max(1,(int)rooms.size()-1)];
        Entity e;
        e.x=(r.x+1+ (r.w-2)* (std::uniform_real_distribution<float>(0,1)(gRng)))*TILE;
        e.y=(r.y+1+ (r.h-2)* (std::uniform_real_distribution<float>(0,1)(gRng)))*TILE;
        e.type=pick(gRng);
        e.maxhp = 2 + level + (e.type%2);
        e.hp=e.maxhp; e.cd=0; e.hurtT=0; e.alive=true;
        if(dist(e.x,e.y,plr.x,plr.y)<160) continue;
        enemies.push_back(e);
    }
    // chests
    int nch = 2 + level/2; if(nch>5)nch=5;
    for(int k=0;k<nch;k++){
        Room&r=rooms[k%rooms.size()];
        chests.push_back({r.x+1+(int)(pick(gRng)%(r.w-2)), r.y+1+(int)(pick(gRng)%(r.h-2)), false});
    }
    // shrine in a middle room
    if(rooms.size()>3){ Room&r=rooms[rooms.size()/2]; shrines.push_back({r.x+r.w/2, r.y+r.h/2, false}); }
}

void revealMap(){
    int ptx=(int)(plr.x/TILE), pty=(int)(plr.y/TILE);
    int R=8;
    for(int j=pty-R;j<=pty+R;j++)
        for(int i=ptx-R;i<=ptx+R;i++)
            if(i>=0&&j>=0&&i<MAP_W&&j<MAP_H) explored[j][i]=true;
}

// ------------------------------------------------------------------ combat
bool solidAt(float x,float y){
    int tx=(int)(x/TILE), ty=(int)(y/TILE);
    if(tx<0||ty<0||tx>=MAP_W||ty>=MAP_H) return true;
    return map[ty][tx]==T_WALL;
}

void tryMove(float&x,float&y,float dx,float dy,float rad){
    float nx=x+dx;
    if(!solidAt(nx-rad,y-rad)&&!solidAt(nx+rad,y-rad)&&!solidAt(nx-rad,y+rad)&&!solidAt(nx+rad,y+rad)) x=nx;
    float ny=y+dy;
    if(!solidAt(x-rad,ny-rad)&&!solidAt(x+rad,ny-rad)&&!solidAt(x-rad,ny+rad)&&!solidAt(x+rad,ny+rad)) y=ny;
}

void doAttack(){
    if(plr.atkT>0.15f) return;
    plr.atkT=0.35f;
    plr.combo=(plr.combo+1)%3;
    float reach=58, arc=1.15f;
    for(auto&e:enemies){
        if(!e.alive) continue;
        float d=dist(plr.x+16,plr.y+16,e.x+16,e.y+16);
        if(d>reach) continue;
        float a=std::atan2(e.y-plr.y,e.x-plr.x);
        float fa=std::atan2(plr.faceY,plr.faceX);
        float diff=std::fabs(std::remainder(a-fa,M_PI*2));
        if(diff<arc){
            e.hp -= (plr.combo==2)?3:2;
            e.hurtT=0.2f;
            float kb=14.0f;
            tryMove(e.x,e.y,std::cos(a)*kb,std::sin(a)*kb,10);
            if(e.hp<=0){
                e.alive=false;
                std::uniform_real_distribution<float> br(0,1);
                if(br(gRng)<0.35f) drops.push_back({e.x,e.y, br(gRng)<0.5f?1:0});
            }
        }
    }
}

// -------------------------------------------------------------------- input
void updatePlay(float dt, const Uint8* ks){
    float spd=210*dt;
    float dx=0,dy=0;
    if(ks[SDL_SCANCODE_W]||ks[SDL_SCANCODE_UP])    dy-=1;
    if(ks[SDL_SCANCODE_S]||ks[SDL_SCANCODE_DOWN])  dy+=1;
    if(ks[SDL_SCANCODE_A]||ks[SDL_SCANCODE_LEFT])  dx-=1;
    if(ks[SDL_SCANCODE_D]||ks[SDL_SCANCODE_RIGHT]) dx+=1;
    if(dx||dy){
        float l=std::hypot(dx,dy); dx/=l; dy/=l;
        plr.faceX=dx; plr.faceY=dy;
        tryMove(plr.x,plr.y,dx*spd,dy*spd,11);
    }
    plr.atkT-=dt; plr.hurtT-=dt;
    if(plr.atkT<-0.25f) plr.combo=0;

    // enemies AI
    for(auto&e:enemies){
        if(!e.alive) continue;
        e.hurtT-=dt; e.cd-=dt;
        float d=dist(e.x,e.y,plr.x,plr.y);
        if(d<300){
            float a=std::atan2(plr.y-e.y,plr.x-e.x);
            if(d>34) tryMove(e.x,e.y,std::cos(a)*spd*0.55f,std::sin(a)*spd*0.55f,10);
            if(d<40 && e.cd<=0){
                e.cd=1.0f; plr.hp-=1; plr.hurtT=0.3f;
                if(plr.hp<=0){ state=S_DEAD; }
            }
        }
    }

    // pickups
    for(auto&dr:drops){
        if(dr.taken) continue;
        if(dist(dr.x+16,dr.y+16,plr.x+16,plr.y+16)<30){
            dr.taken=true;
            if(dr.kind==0) plr.coins+=10+ (int)(std::uniform_int_distribution<int>(0,9)(gRng));
            else { plr.hp=std::min(plr.maxhp,plr.hp+2); }
        }
    }
    // chests
    for(auto&c:chests){
        if(c.opened) continue;
        if(std::abs(c.tx*TILE-plr.x)<34 && std::abs(c.ty*TILE-plr.y)<34){
            c.opened=true;
            plr.coins += 25+(int)(std::uniform_int_distribution<int>(0,25)(gRng));
            msg="Сундук открыт! +" ; msg+=std::to_string(25)+" монет"; msgT=2.0f;
            drops.push_back({c.tx*TILE+20,c.ty*TILE-20,1});
        }
    }
    // shrine heals fully once
    for(auto&s:shrines){
        if(s.used) continue;
        if(std::abs(s.tx*TILE-plr.x)<34 && std::abs(s.ty*TILE-plr.y)<34){
            s.used=true; plr.maxhp+=1; plr.hp=plr.maxhp;
            msg="Алтарь: максимум здоровья +1!"; msgT=2.5f;
        }
    }
    // portal
    if(std::abs(portalTX*TILE-plr.x)<30 && std::abs(portalTY*TILE-plr.y)<30){
        plr.level++;
        genLevel(plr.level);
        msg="Этаж "+std::to_string(plr.level)+". Найди выход!"; msgT=2.5f;
    }

    revealMap();

    // camera
    camX = plr.x + 16 - SCREEN_W/2.0f;
    camY = plr.y + 16 - SCREEN_H/2.0f;
    if(camX<0)camX=0; if(camY<0)camY=0;
    float maxCX=MAP_W*TILE-SCREEN_W, maxCY=MAP_H*TILE-SCREEN_H;
    if(camX>maxCX)camX=maxCX; if(camY>maxCY)camY=maxCY;
}

// ------------------------------------------------------------------- render
void renderWorld(){
    int ptx=(int)((plr.x+16)/TILE), pty=(int)((plr.y+16)/TILE);
    int x0=std::max(0,(int)camX/TILE-1), y0=std::max(0,(int)camY/TILE-1);
    int x1=std::min(MAP_W-1,x0+VIEW_W+1), y1=std::min(MAP_H-1,y0+VIEW_H+1);

    for(int j=y0;j<=y1;j++) for(int i=x0;i<=x1;i++){
        float sx=i*TILE-camX, sy=j*TILE-camY;
        if(!explored[j][i]){
            SDL_SetRenderDrawColor(gRen,8,8,14,255);
            SDL_Rect r{(int)sx,(int)sy,TILE,TILE}; SDL_RenderFillRect(gRen,&r);
            continue;
        }
        const Sprite& t = (map[j][i]==T_WALL)? spWall : spFloor;
        
        if(t.tex){
            SDL_Rect src={0,0,t.w,t.h};
            SDL_Rect dst={(int)sx,(int)sy,TILE,TILE};
            SDL_SetTextureAlphaMod(t.tex, (i==ptx&&j==pty)?255:255);
            SDL_RenderCopy(gRen,t.tex,&src,&dst);
        }
    }

    // portal
    {
        float px=portalTX*TILE-camX+16, py=portalTY*TILE-camY+16;
        double pulse=8*std::sin((SDL_GetTicks()/300.0));
        drawSpr(spPortal,px,py,(TILE*1.4f+ (float)pulse)/spPortal.w);
    }
    // chests
    for(auto&c:chests){
        if(!explored[c.ty][c.tx]) continue;
        float px=c.tx*TILE-camX+16, py=c.ty*TILE-camY+16;
        if(c.opened){ SDL_SetRenderDrawColor(gRen,60,40,20,255); SDL_Rect r{(int)px-12,(int)py-6,24,12}; SDL_RenderFillRect(gRen,&r);}
        else drawSpr(spChest,px,py,(float)TILE/spChest.w*1.1f);
    }
    // shrines
    for(auto&s:shrines){
        if(!explored[s.ty][s.tx]) continue;
        float px=s.tx*TILE-camX+16, py=s.ty*TILE-camY+16;
        if(!s.used) drawSpr(spShrine,px,py,(float)TILE*1.2f/spShrine.h);
    }
    // drops
    for(auto&d:drops){
        if(d.taken) continue;
        float px=d.x-camX+16, py=d.y-camY+16 + 3*std::sin(SDL_GetTicks()/200.0+d.x);
        drawSpr(d.kind? spPotion : spCoin, px, py, 0.35f);
    }
    // enemies
    for(auto&e:enemies){
        if(!e.alive) continue;
        int etx=(int)(e.x/TILE), ety=(int)(e.y/TILE);
        if(etx<0||ety<0||etx>=MAP_W||ety>=MAP_H||!explored[ety][etx]) continue;
        float px=e.x-camX+16, py=e.y-camY+16;
        const Sprite&s=spEnemy[e.type];
        float bob=2*std::sin(SDL_GetTicks()/180.0+e.x);
        if(e.hurtT>0){
            SDL_SetTextureColorMod(s.tex,255,120,120);
            drawSpr(s,px,py+bob,(float)TILE*1.1f/s.h);
            SDL_SetTextureColorMod(s.tex,255,255,255);
        } else drawSpr(s,px,py+bob,(float)TILE*1.1f/s.h);
        // tiny hp bar
        if(e.hp<e.maxhp){
            SDL_SetRenderDrawColor(gRen,40,40,40,255);
            SDL_Rect bar{(int)px-14,(int)py-22,28,4}; SDL_RenderFillRect(gRen,&bar);
            SDL_SetRenderDrawColor(gRen,220,60,60,255);
            bar.w=(int)(28.0f*e.hp/e.maxhp); SDL_RenderFillRect(gRen,&bar);
        }
    }
    // player
    {
        float px=plr.x-camX+16, py=plr.y-camY+16;
        static float lastX=0,lastY=0;
        bool walk = dist(plr.x,plr.y,lastX,lastY)>0.5f;
        lastX=plr.x; lastY=plr.y;
        bool flip = plr.faceX<0;
        const Sprite* body;
        if(plr.atkT>0.0f){
            body = &spAtk[plr.combo==2?1:0];
        } else if(walk){
            body = &spWalk[(SDL_GetTicks()/180)%2];
        } else body=&spPlayer;
        if(!body->tex) body=&spPlayer;
        if(plr.hurtT>0) SDL_SetTextureColorMod(body->tex,255,140,140);
        drawSpr(*body,px,py,(float)TILE*1.3f/body->h, 0, SDL_BLENDMODE_NONE,255,flip);
        if(plr.hurtT>0) SDL_SetTextureColorMod(body->tex,255,255,255);
        // slash arc while attacking
        if(plr.atkT>0.1f){
            float a=std::atan2(plr.faceY,plr.faceX);
            SDL_SetRenderDrawColor(gRen,255,240,180,(Uint8)(plr.atkT*600));
            for(int k=-4;k<=4;k++){
                float aa=a+k*0.14f;
                int x1p=(int)(px+std::cos(aa)*46), y1p=(int)(py+std::sin(aa)*46);
                int x2p=(int)(px+std::cos(aa)*58), y2p=(int)(py+std::sin(aa)*58);
                SDL_RenderDrawLine(gRen,x1p,y1p,x2p,y2p);
            }
        }
    }
}

void renderHUD(){
    // dark strip
    SDL_SetRenderDrawBlendMode(gRen,SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(gRen,0,0,0,140);
    SDL_Rect strip{0,0,SCREEN_W,54}; SDL_RenderFillRect(gRen,&strip);

    // hearts
    for(int i=0;i<plr.maxhp;i++){
        const Sprite& h = (i<plr.hp)?spHeartF:spHeartE;
        if(h.tex){
            SDL_Rect dst{14+i*30,10,26,26};
            SDL_RenderCopy(gRen,h.tex,nullptr,&dst);
        }
    }
    // coins & potion icons
    drawSpr(spCoin,  30+plr.maxhp*30+10, 24, 0.30f);
    text(("x"+std::to_string(plr.coins)).c_str(), fontSmall, 52+plr.maxhp*30, 14,{255,220,120,255});
    drawSpr(spSkull, SCREEN_W-150, 24, 0.28f);
    text(("Этаж "+std::to_string(plr.level)).c_str(), fontBig, SCREEN_W-115, 12,{230,230,240,255});

    // minimap (from sheet section "иконки навыков" area we just draw simple)
    int mmW=MAP_W*2, mmH=MAP_H*2, mmX=SCREEN_W-mmW-12, mmY=SCREEN_H-mmH-12;
    SDL_SetRenderDrawColor(gRen,0,0,0,160);
    SDL_Rect frame{mmX-3,mmY-3,mmW+6,mmH+6}; SDL_RenderFillRect(gRen,&frame);
    for(int j=0;j<MAP_H;j++) for(int i=0;i<MAP_W;i++){
        if(!explored[j][i]) continue;
        SDL_SetRenderDrawColor(gRen,
            map[j][i]==T_WALL? 90:40,
            map[j][i]==T_WALL? 90:40,
            map[j][i]==T_WALL?110:60,255);
        SDL_Rect r{mmX+i*2,mmY+j*2,2,2}; SDL_RenderFillRect(gRen,&r);
    }
    SDL_SetRenderDrawColor(gRen,255,210,60,255);
    SDL_Rect pr{mmX+(int)((plr.x/TILE))*2-1,mmY+(int)((plr.y/TILE))*2-1,3,3}; SDL_RenderFillRect(gRen,&pr);
    SDL_SetRenderDrawColor(gRen,120,255,160,255);
    SDL_Rect po{mmX+portalTX*2-1,mmY+portalTY*2-1,3,3}; SDL_RenderFillRect(gRen,&po);

    if(msgT>0){
        text(msg.c_str(), fontSmall, SCREEN_W/2, 64, {255,240,180,(Uint8)(msgT*255>255?255:msgT*255)}, true);
    }
    text("WASD - движение | ПРОБЕЛ/LMB - атака", fontSmall, 14, SCREEN_H-24,{180,180,200,200});
}

void renderMenu(){
    SDL_SetRenderDrawColor(gRen,10,10,18,255);
    SDL_RenderClear(gRen);
    // show the source sheet faded behind title
    if(spSheet.tex){
        SDL_Rect dst{SCREEN_W/2-360, 120, 720, 480};
        SDL_SetTextureAlphaMod(spSheet.tex,120);
        SDL_RenderCopy(gRen,spSheet.tex,nullptr,&dst);
        SDL_SetTextureAlphaMod(spSheet.tex,255);
    }
    text("РОГАЛИК", fontBig, SCREEN_W/2, 40, {255,210,80,255}, true);
    text("2D рогалик на C++ — ассеты вырезаны из фото-шита", fontSmall, SCREEN_W/2, 95, {220,220,230,255}, true);
    text("Нажми ENTER чтобы начать", fontBig, SCREEN_W/2, 620, {255,255,255,(Uint8)(180+70*std::sin(SDL_GetTicks()/300.0))}, true);
    drawSpr(spPlayer, 200, 300, 1.2f);
    for(int i=0;i<4;i++) drawSpr(spEnemy[i], 1000+ (i%2)*90, 260+(i/2)*90, 0.9f);
}

void renderDead(){
    renderWorld();
    SDL_SetRenderDrawColor(gRen,20,0,0,180);
    SDL_Rect all{0,0,SCREEN_W,SCREEN_H}; SDL_RenderFillRect(gRen,&all);
    drawSpr(spSkull, SCREEN_W/2, 220, 1.4f);
    text("ТЫ ПОГИБ", fontBig, SCREEN_W/2, 320, {255,80,80,255}, true);
    text(("Монет собрано: "+std::to_string(plr.coins)+"   Этажей пройдено: "+std::to_string(plr.level)).c_str(),
         fontSmall, SCREEN_W/2, 380, {255,230,180,255}, true);
    text("ENTER - заново, ESC - выйти", fontSmall, SCREEN_W/2, 430, {220,220,220,255}, true);
}

// --------------------------------------------------------------------- main
int SDL_main(int argc, char** argv){
    if(SDL_Init(SDL_INIT_VIDEO)!=0){ printf("SDL init fail: %s\n",SDL_GetError()); return 1; }
    IMG_Init(IMG_INIT_PNG);
    TTF_Init();
    gWin=SDL_CreateWindow("ROGALIK - 2D Roguelike", SDL_WINDOWPOS_CENTERED,
                          SDL_WINDOWPOS_CENTERED, SCREEN_W, SCREEN_H, SDL_WINDOW_SHOWN);
    gRen=SDL_CreateRenderer(gWin,-1,SDL_RENDERER_ACCELERATED|SDL_RENDERER_PRESENTVSYNC);
    fontBig=TTF_OpenFont("/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",42);
    fontSmall=TTF_OpenFont("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",18);

    auto L=[&](Sprite& s,const char* p){ s=loadTex(p,gRen); };
    L(spPlayer,"assets/player.png");
    L(spWalk[0],"assets/walk_0.png"); L(spWalk[1],"assets/walk_1.png");
    L(spAtk[0],"assets/attack_a.png"); L(spAtk[1],"assets/attack_b.png");
    for(int i=0;i<4;i++){ char b[64]; sprintf(b,"assets/enemy_%d.png",i); L(spEnemy[i],b); }
    L(spFloor,"assets/tile_floor.png"); L(spWall,"assets/tile_wall.png");
    L(spChest,"assets/chest_closed.png"); L(spShrine,"assets/shrine.png");
    L(spPortal,"assets/portal_exit.png");
    L(spHeartF,"assets/heart_full.png"); L(spHeartE,"assets/heart_empty.png");
    L(spCoin,"assets/icon_coin.png"); L(spPotion,"assets/icon_potion.png");
    L(spSkull,"assets/icon_skull.png");
    L(spSheet,"assets/sheet.png");

    plr.maxhp=5; plr.hp=5; plr.coins=0; plr.level=1; plr.atkT=-1; plr.hurtT=0;
    plr.faceX=1; plr.faceY=0; plr.combo=0;
    genLevel(1);

    ticksLast=SDL_GetTicks();
    while(running){
        Uint64 now=SDL_GetTicks();
        float dt=(now-ticksLast)/1000.0f; ticksLast=now;
        if(dt>0.1f) dt=0.1f;
        msgT-=dt;

        SDL_Event ev;
        while(SDL_PollEvent(&ev)){
            if(ev.type==SDL_QUIT) running=false;
            if(ev.type==SDL_KEYDOWN){
                if(ev.key.keysym.sym==SDL_SCANCODE_ESCAPE) running=false;
                if(state==S_MENU && ev.key.keysym.sym==SDL_SCANCODE_RETURN){
                    state=S_PLAY; plr.hp=plr.maxhp; genLevel(1);
                }
                if(state==S_DEAD && ev.key.keysym.sym==SDL_SCANCODE_RETURN){
                    plr.hp=plr.maxhp; plr.coins=0; plr.level=1; genLevel(1); state=S_PLAY;
                }
                if(state==S_PLAY && ev.key.keysym.sym==SDL_SCANCODE_SPACE) doAttack();
            }
            if(ev.type==SDL_MOUSEBUTTONDOWN && state==S_PLAY){
                float mx=ev.button.x+camX, my=ev.button.y+camY;
                plr.faceX=mx-(plr.x+16); plr.faceY=my-(plr.y+16);
                float l=std::hypot(plr.faceX,plr.faceY); if(l>0){plr.faceX/=l;plr.faceY/=l;}
                doAttack();
            }
        }

        if(state==S_PLAY){
            const Uint8* ks=SDL_GetKeyboardState(nullptr);
            updatePlay(dt,ks);
        }

        SDL_SetRenderDrawColor(gRen,10,10,18,255);
        SDL_RenderClear(gRen);
        if(state==S_MENU) renderMenu();
        else if(state==S_PLAY){ renderWorld(); renderHUD(); }
        else if(state==S_DEAD) renderDead();
        SDL_RenderPresent(gRen);
    }

    TTF_CloseFont(fontBig); TTF_CloseFont(fontSmall);
    TTF_Quit(); IMG_Quit();
    SDL_DestroyRenderer(gRen); SDL_DestroyWindow(gWin);
    SDL_Quit();
    return 0;
}
#ifndef _WIN32
int main(int argc,char**argv){ return SDL_main(argc,argv); }
#endif
