#include "game_display.h"

#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_timer.h"

static SemaphoreHandle_t s_mu;
static char s_state[160];
static int s_marks[2] = {-1, -1};
static int64_t s_mark_at;
static int64_t s_last_update;
static int64_t s_dice_roll_at;
static bool s_frame;
static uint16_t rgb(uint16_t c) { return (uint16_t)((c << 8) | (c >> 8)); }
#define GAME_CANVAS 466
#define GAME_CENTER 232
#define GAME_Y_OFFSET 320
#define GAME_SCALE_NUM 3
#define GAME_SCALE_DEN 4
static bool showing(const char* s);
enum {
    C_SHADOW = 0x0000, C_SCREEN = 0x0841, C_PANEL = 0x18e3, C_TILE = 0x2104, C_EDGE = 0x3186,
    C_TEXT = 0xef5d, C_MUTED = 0x8c92, C_CREAM = 0xf7bd, C_SAGE = 0x55af, C_CORAL = 0xfb47,
    C_RED = 0xe249, C_GOLD = 0xf628, C_WATER_A = 0x1a28, C_WATER_B = 0x22cb,
};

static void px(uint16_t* b, int bx, int by, int w, int h, int x, int y, uint16_t c) {
    const int gx = GAME_CENTER + ((x - GAME_CENTER) * GAME_SCALE_NUM) / GAME_SCALE_DEN;
    const int gy = GAME_Y_OFFSET + ((y - GAME_CENTER) * GAME_SCALE_NUM) / GAME_SCALE_DEN;
    const int tx = GAME_CENTER * 2 - gy;
    const int ty = gx;
    if (tx >= bx && tx < bx + w && ty >= by && ty < by + h) b[(ty - by) * w + tx - bx] = rgb(c);
}
static void screen_px(uint16_t* b,int bx,int by,int w,int h,int x,int y,uint16_t c) {
    if(x>=bx&&x<bx+w&&y>=by&&y<by+h)b[(y-by)*w+x-bx]=rgb(c);
}
static void screen_ellipse(uint16_t* b,int bx,int by,int w,int h,int cx,int cy,int rx,int ry,uint16_t c) {
    const int x0=cx-rx<bx?bx:cx-rx,x1=cx+rx>=bx+w?bx+w-1:cx+rx;
    const int y0=cy-ry<by?by:cy-ry,y1=cy+ry>=by+h?by+h-1:cy+ry;
    const int rr=rx*rx*ry*ry;
    for(int y=y0;y<=y1;y++)for(int x=x0;x<=x1;x++) {
        const int dx=x-cx,dy=y-cy;
        if(dx*dx*ry*ry+dy*dy*rx*rx<=rr)screen_px(b,bx,by,w,h,x,y,c);
    }
}
bool game_display_is_dice(void) {
    if(!s_mu)return false;
    xSemaphoreTake(s_mu,portMAX_DELAY);
    const bool dice=showing(s_state)&&strncmp(s_state,"dice ",5)==0;
    xSemaphoreGive(s_mu);
    return dice;
}
static bool source_clip(int bx,int by,int w,int h,int* x0,int* y0,int* x1,int* y1) {
    *x0=GAME_CENTER+((by-GAME_CENTER)*GAME_SCALE_DEN)/GAME_SCALE_NUM-2;
    *x1=GAME_CENTER+((by+h-GAME_CENTER)*GAME_SCALE_DEN)/GAME_SCALE_NUM+3;
    *y0=GAME_CENTER+((GAME_CENTER*2-(bx+w)-GAME_Y_OFFSET)*GAME_SCALE_DEN)/GAME_SCALE_NUM-2;
    *y1=GAME_CENTER+((GAME_CENTER*2-bx-GAME_Y_OFFSET)*GAME_SCALE_DEN)/GAME_SCALE_NUM+3;
    if(*x0<0)*x0=0;
    if(*y0<0)*y0=0;
    if(*x1>GAME_CANVAS)*x1=GAME_CANVAS;
    if(*y1>GAME_CANVAS)*y1=GAME_CANVAS;
    return *x0<*x1&&*y0<*y1;
}
static void rect(uint16_t* b, int bx, int by, int w, int h, int x, int y, int rw, int rh, uint16_t c) {
    int sx0,sy0,sx1,sy1;if(!source_clip(bx,by,w,h,&sx0,&sy0,&sx1,&sy1))return;
    int x0=x<sx0?sx0:x,x1=x+rw>sx1?sx1:x+rw,y0=y<sy0?sy0:y,y1=y+rh>sy1?sy1:y+rh;
    if(x0>=x1||y0>=y1)return;
    for(int yy=y0;yy<y1;yy++)for(int xx=x0;xx<x1;xx++)px(b,bx,by,w,h,xx,yy,c);
}
static void round_rect(uint16_t* b,int bx,int by,int w,int h,int x,int y,int rw,int rh,int r,uint16_t c) {
    int sx0,sy0,sx1,sy1;if(!source_clip(bx,by,w,h,&sx0,&sy0,&sx1,&sy1))return;
    int x0=x<sx0?sx0:x, x1=x+rw>sx1?sx1:x+rw;
    int y0=y<sy0?sy0:y, y1=y+rh>sy1?sy1:y+rh;
    if(x0>=x1||y0>=y1)return;
    const int rr=r*r;
    for(int yy=y0;yy<y1;yy++) {
        int cy=yy<y+r?y+r:yy>=y+rh-r?y+rh-r-1:yy;
        for(int xx=x0;xx<x1;xx++) {
            int cx=xx<x+r?x+r:xx>=x+rw-r?x+rw-r-1:xx;
            int dx=xx-cx,dy=yy-cy;
            if(dx*dx+dy*dy<=rr)px(b,bx,by,w,h,xx,yy,c);
        }
    }
}
static void circle(uint16_t* b, int bx, int by, int w, int h, int cx, int cy, int r, uint16_t c) {
    for (int y = -r; y <= r; y++) for (int x = -r; x <= r; x++) if (x*x + y*y <= r*r) px(b,bx,by,w,h,cx+x,cy+y,c);
}
static void ring(uint16_t* b,int bx,int by,int w,int h,int cx,int cy,int r,int thick,uint16_t c) {
    for(int y=-r;y<=r;y++)for(int x=-r;x<=r;x++){int q=x*x+y*y;if(q<=r*r&&q>=(r-thick)*(r-thick))px(b,bx,by,w,h,cx+x,cy+y,c);}
}
static void line(uint16_t* b,int bx,int by,int w,int h,int x0,int y0,int x1,int y1,uint16_t c) {
    int dx=x1>x0?x1-x0:x0-x1, sx=x0<x1?1:-1, dy=y1>y0?y0-y1:y1-y0, sy=y0<y1?1:-1, e=dx+dy;
    for (;;) { px(b,bx,by,w,h,x0,y0,c); if(x0==x1&&y0==y1)break; int e2=2*e; if(e2>=dy){e+=dy;x0+=sx;} if(e2<=dx){e+=dx;y0+=sy;} }
}
static const uint8_t* glyph(char c) {
    static const uint8_t g[26][5] = {
      {0x7e,0x11,0x11,0x11,0x7e},{0x7f,0x49,0x49,0x49,0x36},{0x3e,0x41,0x41,0x41,0x22},{0x7f,0x41,0x41,0x22,0x1c},{0x7f,0x49,0x49,0x49,0x41},{0x7f,0x09,0x09,0x09,0x01},{0x3e,0x41,0x49,0x49,0x7a},{0x7f,0x08,0x08,0x08,0x7f},{0x00,0x41,0x7f,0x41,0x00},{0x20,0x40,0x41,0x3f,0x01},{0x7f,0x08,0x14,0x22,0x41},{0x7f,0x40,0x40,0x40,0x40},{0x7f,0x02,0x0c,0x02,0x7f},{0x7f,0x04,0x08,0x10,0x7f},{0x3e,0x41,0x41,0x41,0x3e},{0x7f,0x09,0x09,0x09,0x06},{0x3e,0x41,0x51,0x21,0x5e},{0x7f,0x09,0x19,0x29,0x46},{0x46,0x49,0x49,0x49,0x31},{0x01,0x01,0x7f,0x01,0x01},{0x3f,0x40,0x40,0x40,0x3f},{0x1f,0x20,0x40,0x20,0x1f},{0x7f,0x20,0x18,0x20,0x7f},{0x63,0x14,0x08,0x14,0x63},{0x07,0x08,0x70,0x08,0x07},{0x61,0x51,0x49,0x45,0x43}
    };
    if (c >= 'a' && c <= 'z') c -= 32;
    return c >= 'A' && c <= 'Z' ? g[c-'A'] : NULL;
}
static void text(uint16_t* b,int bx,int by,int w,int h,int x,int y,const char* s,int scale,uint16_t c) {
    for (; *s; s++, x += 6*scale) { const uint8_t* q=glyph(*s); if(!q) continue;
      for(int col=0;col<5;col++)for(int row=0;row<7;row++)if(q[col]&(1<<row))rect(b,bx,by,w,h,x+col*scale,y+row*scale,scale,scale,c); }
}
static void perspective_cell(uint16_t* b,int bx,int by,int w,int h,int x,int y,int width,int height,
                             int cols,int rows,int row,int col,int top_inset,uint16_t color) {
    const int y0=y+row*height/rows,y1=y+(row+1)*height/rows;
    const int inset0=top_inset*(rows-row)/rows,inset1=top_inset*(rows-row-1)/rows;
    const int width0=width-2*inset0,width1=width-2*inset1;
    const int left0=x+inset0+col*width0/cols,right0=x+inset0+(col+1)*width0/cols;
    const int left1=x+inset1+col*width1/cols,right1=x+inset1+(col+1)*width1/cols;
    int sx0,sy0,sx1,sy1;if(!source_clip(bx,by,w,h,&sx0,&sy0,&sx1,&sy1))return;
    int yy0=y0<sy0?sy0:y0,yy1=y1>sy1?sy1:y1;
    for(int yy=yy0;yy<yy1;yy++) {
        const int offset=yy-y0,span=y1-y0;
        const int left=left0+(left1-left0)*offset/span;
        const int right=right0+(right1-right0)*offset/span;
        int xx0=left<sx0?sx0:left,xx1=right>sx1?sx1:right;
        for(int xx=xx0;xx<xx1;xx++)px(b,bx,by,w,h,xx,yy,color);
    }
}
static void perspective_center(int x,int y,int width,int height,int cols,int rows,
                               int row,int col,int top_inset,int* cx,int* cy) {
    const int inset=top_inset*(2*rows-2*row-1)/(2*rows);
    const int row_width=width-2*inset;
    *cx=x+inset+(2*col+1)*row_width/(2*cols);
    *cy=y+(2*row+1)*height/(2*rows);
}
static void board_frame(uint16_t* b,int bx,int by,int w,int h,int x,int y,int width,int height,
                        int cols,int rows,int top_inset,bool ocean) {
    for(int r=0;r<rows;r++)for(int c=0;c<cols;c++)
        perspective_cell(b,bx,by,w,h,x,y,width,height,cols,rows,r,c,top_inset,
            ocean?(((r+c)&1)?C_WATER_B:C_WATER_A):(((r+c)&1)?C_SAGE:C_CREAM));
    line(b,bx,by,w,h,x+top_inset,y,x+width-top_inset,y,C_EDGE);
    line(b,bx,by,w,h,x,y+height,x+width,y+height,C_EDGE);
    line(b,bx,by,w,h,x+top_inset,y,x,y+height,C_EDGE);
    line(b,bx,by,w,h,x+width-top_inset,y,x+width,y+height,C_EDGE);
}
static void piece_rect(uint16_t* b,int bx,int by,int w,int h,int x,int y,int rw,int rh,uint16_t body,uint16_t edge) {
    rect(b,bx,by,w,h,x-1,y-1,rw+2,rh+2,edge);
    rect(b,bx,by,w,h,x,y,rw,rh,body);
}
static void piece_circle(uint16_t* b,int bx,int by,int w,int h,int x,int y,int r,uint16_t body,uint16_t edge) {
    circle(b,bx,by,w,h,x,y,r+1,edge);
    circle(b,bx,by,w,h,x,y,r,body);
}
static void chess_piece(uint16_t* b,int bx,int by,int w,int h,int x,int y,char type,bool white) {
    const uint16_t body=white?C_CREAM:0x4a69, edge=white?C_PANEL:C_CREAM, detail=white?C_CORAL:C_CREAM;
    piece_rect(b,bx,by,w,h,x-11,y+9,22,4,body,edge); piece_rect(b,bx,by,w,h,x-8,y+5,16,4,body,edge);
    switch(type) {
        case 'P':
            piece_circle(b,bx,by,w,h,x,y-8,4,body,edge); piece_circle(b,bx,by,w,h,x,y,7,body,edge);
            piece_rect(b,bx,by,w,h,x-5,y-3,10,6,body,edge); break;
        case 'R':
            piece_rect(b,bx,by,w,h,x-8,y-7,16,12,body,edge);
            piece_rect(b,bx,by,w,h,x-9,y-14,18,5,body,edge);
            piece_rect(b,bx,by,w,h,x-9,y-17,5,4,body,edge); piece_rect(b,bx,by,w,h,x-2,y-17,5,4,body,edge); piece_rect(b,bx,by,w,h,x+5,y-17,5,4,body,edge);
            break;
        case 'N':
            piece_circle(b,bx,by,w,h,x-2,y+1,8,body,edge); piece_circle(b,bx,by,w,h,x+3,y-8,5,body,edge);
            piece_rect(b,bx,by,w,h,x+4,y-10,8,4,body,edge); circle(b,bx,by,w,h,x+4,y-9,1,detail);
            piece_rect(b,bx,by,w,h,x-6,y-7,8,5,body,edge); break;
        case 'B':
            piece_circle(b,bx,by,w,h,x,y-10,4,body,edge); piece_circle(b,bx,by,w,h,x,y-1,7,body,edge);
            piece_rect(b,bx,by,w,h,x-5,y-7,10,8,body,edge); line(b,bx,by,w,h,x-2,y-13,x+2,y-8,detail); break;
        case 'Q':
            piece_circle(b,bx,by,w,h,x-7,y-12,2,body,edge); piece_circle(b,bx,by,w,h,x,y-15,2,body,edge); piece_circle(b,bx,by,w,h,x+7,y-12,2,body,edge);
            piece_circle(b,bx,by,w,h,x,y-4,7,body,edge); piece_rect(b,bx,by,w,h,x-7,y-9,14,7,body,edge);
            line(b,bx,by,w,h,x-7,y-12,x-4,y-4,detail); line(b,bx,by,w,h,x+7,y-12,x+4,y-4,detail); break;
        case 'K':
            piece_circle(b,bx,by,w,h,x,y-5,7,body,edge); piece_rect(b,bx,by,w,h,x-5,y-11,10,6,body,edge);
            piece_rect(b,bx,by,w,h,x-2,y-19,4,10,body,edge); piece_rect(b,bx,by,w,h,x-6,y-16,12,3,body,edge); break;
    }
}
static void ship_icon(uint16_t* b,int bx,int by,int w,int h,int cx,int cy) {
    rect(b,bx,by,w,h,cx-7,cy-2,14,5,C_SAGE);
    rect(b,bx,by,w,h,cx-4,cy-5,7,3,C_CREAM);
    px(b,bx,by,w,h,cx,cy-7,C_CORAL);
}
static const int s_pip_count[7]={0,1,2,3,4,5,6};
static const int s_pip_x[7][6]={{0},{29},{16,42},{16,29,42},{16,42,16,42},{16,42,29,16,42},{16,42,16,42,16,42}};
static const int s_pip_y[7][6]={{0},{36},{16,56},{16,36,56},{16,16,56,56},{16,16,36,56,56},{16,16,36,36,56,56}};
static void die(uint16_t* b,int bx,int by,int w,int h,int x,int y,int value) {
    if(value<1||value>6)return;
    for(int i=0;i<s_pip_count[value];i++)
        circle(b,bx,by,w,h,x+s_pip_x[value][i],y+s_pip_y[value][i],4,C_CORAL);
}
static void dice_roll_effect(uint16_t* b,int bx,int by,int w,int h,const char* s,const char* d,
                             int64_t now,int64_t roll_at) {
    const int64_t age=now-roll_at;
    const bool rolling=!strcmp(s,"dice")&&d[0]=='R'&&roll_at>0&&age>=0&&age<1700000;
    if(!rolling)return;
    const int values_at=(d[0]=='R'||d[0]=='S')?1:0;
    int values[2]={1,1};
    if(strlen(d+values_at)>=2)for(int i=0;i<2;i++)if(d[values_at+i]>='1'&&d[values_at+i]<='6')values[i]=d[values_at+i]-'0';
    const int cy=38;
    int split=0,value=values[0];
    if(age<240000) {
        const int merge=(int)(age*1000/240000),gap=33-(33*merge/1000),r=13+(4*merge/1000);
        screen_ellipse(b,bx,by,w,h,233-gap,cy,r,r,C_SAGE);
        screen_ellipse(b,bx,by,w,h,233+gap,cy,r,r,C_SAGE);
        return;
    }
    if(age<430000|| (age>=1080000&&age<1260000)) {
        const int t=(int)((age<430000?age-240000:age-1080000)/18000)%20;
        const int bounce=t<10?t:20-t;
        screen_ellipse(b,bx,by,w,h,233+(bounce-5)*2,cy+5-bounce,17,17,C_SAGE);
        return;
    }
    if(age<900000) {
        split=(int)((age-430000)*1000/470000);
    } else if(age<1080000) {
        split=1000-(int)((age-900000)*1000/180000);
    } else {
        value=values[1];
        split=(int)((age-1260000)*1000/440000);
    }
    if(split>1000)split=1000;
    const int orb=17-(16*split/1000);
    if(orb>1)screen_ellipse(b,bx,by,w,h,233,cy,orb,orb,C_SAGE);
    for(int i=0;i<s_pip_count[value];i++) {
        const int ox=(s_pip_x[value][i]-29)*14/13,oy=(s_pip_y[value][i]-36)*14/20;
        screen_ellipse(b,bx,by,w,h,233+ox*split/1000,cy+oy*split/1000,
                        1+2*split/1000,1+2*split/1000,C_WATER_A);
    }
}
static void rps_icon(uint16_t* b,int bx,int by,int w,int h,int cx,int cy,char type,uint16_t c) {
    if(type=='R') {
        circle(b,bx,by,w,h,cx,cy,32,c); circle(b,bx,by,w,h,cx-17,cy+19,13,c); circle(b,bx,by,w,h,cx+17,cy+19,13,c);
        line(b,bx,by,w,h,cx-19,cy-10,cx-9,cy-19,0xffdf); line(b,bx,by,w,h,cx+8,cy-20,cx+18,cy-11,0xffdf);
    } else if(type=='P') {
        rect(b,bx,by,w,h,cx-23,cy-31,46,62,c); rect(b,bx,by,w,h,cx-13,cy-14,26,3,0xffdf);
        rect(b,bx,by,w,h,cx-13,cy-4,26,3,0xffdf); rect(b,bx,by,w,h,cx-13,cy+6,19,3,0xffdf);
        rect(b,bx,by,w,h,cx+14,cy-31,9,9,0xc6d3);
    } else if(type=='S') {
        circle(b,bx,by,w,h,cx-13,cy+19,10,c); circle(b,bx,by,w,h,cx+13,cy+19,10,c);
        circle(b,bx,by,w,h,cx-13,cy+19,4,0x1018); circle(b,bx,by,w,h,cx+13,cy+19,4,0x1018);
        line(b,bx,by,w,h,cx-7,cy+12,cx+24,cy-25,c); line(b,bx,by,w,h,cx+7,cy+12,cx-24,cy-25,c);
        line(b,bx,by,w,h,cx+24,cy-25,cx+20,cy-10,0xffdf); line(b,bx,by,w,h,cx-24,cy-25,cx-20,cy-10,0xffdf);
    }
}
bool game_display_set(const char* state) {
    if (!s_mu) s_mu=xSemaphoreCreateMutex();
    if (!s_mu) return false;
    xSemaphoreTake(s_mu,portMAX_DELAY);
    bool changed=strcmp(s_state,state)!=0;
    const bool clear=!state[0]||strncmp(state,"clear",5)==0;
    const bool rolling_dice=strncmp(state,"dice R",6)==0;
    const bool was_rolling_dice=strncmp(s_state,"dice R",6)==0;
    s_last_update=clear?0:esp_timer_get_time();
    if(changed){
      const int64_t changed_at=esp_timer_get_time();
      const char* old=strchr(s_state,' ');const char* now=strchr(state,' ');s_marks[0]=s_marks[1]=-1;
      if(old&&now&&!strncmp(s_state,state,(size_t)(old-s_state+1))){int found=0;for(int i=0;old[1+i]&&now[1+i];i++)if(old[1+i]!=now[1+i]&&found<2)s_marks[found++]=i;}
      if(rolling_dice&&!was_rolling_dice)s_dice_roll_at=changed_at;
      else if(strncmp(state,"dice ",5)!=0)s_dice_roll_at=0;
      s_mark_at=changed_at;strncpy(s_state,state,sizeof(s_state)-1);s_state[sizeof(s_state)-1]=0;
      s_frame = !clear;
    }
    xSemaphoreGive(s_mu); return changed;
}
static bool showing(const char* s) { return s[0] && strncmp(s, "clear", 5) != 0; }
static int hex_nibble(char c) {
    if(c>='0'&&c<='9')return c-'0';
    if(c>='a'&&c<='f')return c-'a'+10;
    if(c>='A'&&c<='F')return c-'A'+10;
    return -1;
}
void game_display_keepalive(void) {
    if(!s_mu)return;
    xSemaphoreTake(s_mu,portMAX_DELAY);
    if(showing(s_state))s_last_update=esp_timer_get_time();
    xSemaphoreGive(s_mu);
}
bool game_display_expire(void) {
    if(!s_mu)return false;
    xSemaphoreTake(s_mu,portMAX_DELAY);
    const bool expired=showing(s_state)&&s_last_update>0&&esp_timer_get_time()-s_last_update>=60000000LL;
    if(expired){s_state[0]=0;s_last_update=0;s_dice_roll_at=0;s_frame=false;s_marks[0]=s_marks[1]=-1;}
    xSemaphoreGive(s_mu);
    return expired;
}
bool game_display_active(void) {
    if (!s_mu) return false;
    xSemaphoreTake(s_mu, portMAX_DELAY);
    bool on = showing(s_state);
    xSemaphoreGive(s_mu);
    return on;
}
bool game_display_take_frame(void) {
    bool frame = s_frame;
    s_frame = false;
    return frame;
}
void game_display_draw(uint16_t* b,int bx,int by,int w,int h) {
    char s[sizeof(s_state)];int marks[2];int64_t mark_at,dice_roll_at;if(!s_mu)return; xSemaphoreTake(s_mu,portMAX_DELAY);strcpy(s,s_state);marks[0]=s_marks[0];marks[1]=s_marks[1];mark_at=s_mark_at;dice_roll_at=s_dice_roll_at;xSemaphoreGive(s_mu);
    if(!showing(s))return;
    char* d=strchr(s,' ');if(!d)return;*d++=0;
    const int64_t now=esp_timer_get_time();
    int64_t age=now-mark_at;int pulse=age>=0&&age<900000?(int)(3+5*(0.5f+0.5f*(1.f-(float)age/900000.f))):0;
    if(!strcmp(s,"ttt")&&strlen(d)>=9) {
        const int x=102,y=120,size=262,top_inset=22;
        board_frame(b,bx,by,w,h,x,y,size,size,3,3,top_inset,false);
        for(int i=0;i<9;i++) {
            int cx,cy;perspective_center(x,y,size,size,3,3,i/3,i%3,top_inset,&cx,&cy);
            if(d[i]=='X')for(int k=-2;k<=2;k++) {
                line(b,bx,by,w,h,cx-21,cy-21+k,cx+21,cy+21+k,C_CORAL);
                line(b,bx,by,w,h,cx-21,cy+21+k,cx+21,cy-21+k,C_CORAL);
            } else if(d[i]=='O') ring(b,bx,by,w,h,cx,cy,22,5,C_SAGE);
            if(i==marks[0]||i==marks[1])ring(b,bx,by,w,h,cx,cy,27,3,C_CREAM);
        }
    } else if(!strcmp(s,"c4")&&strlen(d)>=42) {
        const int x=86,y=127,width=294,height=252,top_inset=22;
        board_frame(b,bx,by,w,h,x,y,width,height,7,6,top_inset,true);
        for(int i=0;i<42;i++) {
            int cx,cy;perspective_center(x,y,width,height,7,6,i/7,i%7,top_inset,&cx,&cy);
            const int color=d[i]=='R'?C_RED:d[i]=='Y'?C_GOLD:C_SCREEN;
            circle(b,bx,by,w,h,cx,cy,15,color);
            if(d[i]=='R'||d[i]=='Y') {
                circle(b,bx,by,w,h,cx-4,cy-5,3,d[i]=='R'?C_CORAL:C_CREAM);
                if(i==marks[0]||i==marks[1])ring(b,bx,by,w,h,cx,cy,20+pulse,3,C_CREAM);
            } else ring(b,bx,by,w,h,cx,cy,15,2,C_WATER_B);
        }
    } else if(!strcmp(s,"bs")&&strlen(d)>=128) {
        const int cell=23,y=176,xs[2]={27,255},top_inset=16;
        text(b,bx,by,w,h,89,148,"ENEMY",2,C_MUTED);
        text(b,bx,by,w,h,287,148,"YOUR FLEET",2,C_MUTED);
        for(int g=0;g<2;g++) {
            const int x=xs[g]; board_frame(b,bx,by,w,h,x,y,cell*8,cell*8,8,8,top_inset,true);
            for(int i=0;i<64;i++) {
                const char q=d[g*64+i]; int cx,cy;
                perspective_center(x,y,cell*8,cell*8,8,8,i/8,i%8,top_inset,&cx,&cy);
                if(q=='h') { circle(b,bx,by,w,h,cx,cy,5,C_CORAL); line(b,bx,by,w,h,cx-3,cy-3,cx+3,cy+3,C_CREAM); line(b,bx,by,w,h,cx-3,cy+3,cx+3,cy-3,C_CREAM); }
                else if(q=='m') ring(b,bx,by,w,h,cx,cy,5,2,C_CREAM);
                else if(q=='S') ship_icon(b,bx,by,w,h,cx,cy);
                const int m=g*64+i;
                if(marks[0]==m||marks[1]==m)ring(b,bx,by,w,h,cx,cy,8+pulse,2,C_CORAL);
            }
        }
    } else if(!strcmp(s,"ch")&&strlen(d)>=64) {
        const int x=73,y=91,cell=40,top_inset=28; board_frame(b,bx,by,w,h,x,y,cell*8,cell*8,8,8,top_inset,false);
        int selected=-1;const char* move_mask=NULL;
        if(strlen(d)>=132&&d[64]==' '&&d[67]==' ') {
            const int hi=hex_nibble(d[65]),lo=hex_nibble(d[66]);
            if(hi>=0&&lo>=0)selected=hi*16+lo;
            bool valid=true;for(int i=0;i<64;i++)if(d[68+i]!='0'&&d[68+i]!='1')valid=false;
            if(valid)move_mask=d+68;
        }
        for(int i=0;i<64;i++) {
            int cx,cy;perspective_center(x,y,cell*8,cell*8,8,8,i/8,i%8,top_inset,&cx,&cy);
            if(move_mask&&move_mask[i]=='1')perspective_cell(b,bx,by,w,h,x,y,cell*8,cell*8,8,8,i/8,i%8,top_inset,d[i]=='-'?C_GOLD:C_RED);
            if(i==selected)perspective_cell(b,bx,by,w,h,x,y,cell*8,cell*8,8,8,i/8,i%8,top_inset,C_CORAL);
            if(i==marks[0]||i==marks[1])ring(b,bx,by,w,h,cx,cy,17,3,C_CORAL);
            if(d[i]!='-') {
                const bool white=d[i]>='A'&&d[i]<='Z';
                char type=d[i]; if(type>='a'&&type<='z')type-=32;
                chess_piece(b,bx,by,w,h,cx,cy,type,white);
            }
            if(move_mask&&move_mask[i]=='1')ring(b,bx,by,w,h,cx,cy,d[i]=='-'?12:18,3,d[i]=='-'?C_CREAM:C_RED);
            if(i==selected)ring(b,bx,by,w,h,cx,cy,21,3,C_CORAL);
        }
    } else if(!strcmp(s,"dice")&&strlen(d)>=4) {
        const bool has_mode=strlen(d)>=5&&(d[0]=='R'||d[0]=='S');
        const char* values=d+(has_mode?1:0);
        text(b,bx,by,w,h,215,111,"YOU",2,C_MUTED);
        die(b,bx,by,w,h,157,127,values[0]-'0'); die(b,bx,by,w,h,241,127,values[1]-'0');
        text(b,bx,by,w,h,215,235,"HEX",2,C_MUTED);
        die(b,bx,by,w,h,157,251,values[2]-'0'); die(b,bx,by,w,h,241,251,values[3]-'0');
    } else if(!strcmp(s,"rps")&&strlen(d)>=2) {
        for(int i=0;i<2;i++) {
            const int x=i?246:75,cx=x+72,y=144; const char type=d[i];
            round_rect(b,bx,by,w,h,x+2,y+3,145,180,13,C_SHADOW);
            round_rect(b,bx,by,w,h,x,y,145,180,13,C_EDGE);
            round_rect(b,bx,by,w,h,x+2,y+2,141,176,11,C_TILE);
            if(type=='R'||type=='P'||type=='S')rps_icon(b,bx,by,w,h,cx,y+78,type,i?C_SAGE:C_CORAL);
            else { ring(b,bx,by,w,h,cx,y+76,25,3,C_EDGE); circle(b,bx,by,w,h,cx,y+76,4,C_MUTED); }
            text(b,bx,by,w,h,x+44,y+151,i?"HEX":"YOU",2,i?C_SAGE:C_CORAL);
        }
    }
    if(!strcmp(s,"ttt")||!strcmp(s,"c4")||!strcmp(s,"bs")||!strcmp(s,"ch")||!strcmp(s,"dice")||!strcmp(s,"rps"))
        dice_roll_effect(b,bx,by,w,h,s,d,now,dice_roll_at);
}
