// Camera cards are positioned from the same native panes as the assists.
extern "C" unsigned mk8_camera_menu_state(unsigned *, bool *);
extern "C" void mk8_camera_menu_rect(unsigned, unsigned *, unsigned *, unsigned *);
extern "C" const char *mk8_camera_menu_view(unsigned);

static void mk8_draw_camera_menu(ImVec2 display, unsigned visible, unsigned players, bool parts) {
    if (display.x <= 0 || display.y <= 0) return;
    float sx=display.x/1280.f, sy=display.y/720.f;
    float scale=fminf(sx,sy);
    if (g_settings.aspect != ASPECT_UNLOCKED) sx=sy=scale;
    const ImVec2 origin((display.x-1280*sx)*.5f,(display.y-720*sy)*.5f);
    const ImU32 accents[]={IM_COL32(255,216,75,255), IM_COL32(94,222,255,255),
                          IM_COL32(255,145,152,255), IM_COL32(150,237,118,255)};
    ImDrawList *draw=ImGui::GetBackgroundDrawList();
    ImFont *font=ImGui::GetFont();
    for (unsigned seat=0; seat<players; seat++) {
        if (!(visible & (1u<<seat))) continue;
        unsigned x,y,w;
        mk8_camera_menu_rect(seat,&x,&y,&w);
        if (!w) continue;
        ImVec2 start(origin.x+x*sx,origin.y+y*sy);
        bool solo_pause=!parts && players==1;
        ImVec2 end(start.x+w*sx,start.y+(solo_pause ? 76 : 48)*sy);
        float corner=4*scale;
        draw->AddRectFilled(start,end,IM_COL32(20,25,31,229),corner);
        draw->AddRect(start,end,IM_COL32(190,196,202,150),corner);
        draw->AddRectFilled(ImVec2(start.x+3*scale,start.y+5*sy),
                            ImVec2(start.x+6*scale,end.y-5*sy),accents[seat],2*scale);
        char label[16]="Camera";
        if (players>1) snprintf(label,sizeof label,"P%u Camera",seat+1);
        const char *hint=parts ? "Click stick + tilt" : "D-pad / click stick + tilt";
        float small=14*scale;
        float hint_width=font->CalcTextSizeA(small,FLT_MAX,0,hint).x;
        draw->AddText(font,small,ImVec2(start.x+12*scale,start.y+5*sy),accents[seat],label);
        if (hint_width+font->CalcTextSizeA(small,FLT_MAX,0,label).x+26*scale<end.x-start.x)
            draw->AddText(font,small,ImVec2(end.x-hint_width-10*scale,start.y+5*sy),
                          IM_COL32(232,235,239,224),hint);
        const char *mode=mk8_camera_menu_view(seat);
        float size=(solo_pause ? 23 : 20)*scale;
        float measure=font->CalcTextSizeA(size,FLT_MAX,0,mode).x;
        size*=fminf(1.f,(end.x-start.x-42*scale)/measure);
        float center=(start.x+end.x)*.5f, row=start.y+(solo_pause ? 46 : 32)*sy;
        draw->AddText(font,size,ImVec2(center-font->CalcTextSizeA(size,FLT_MAX,0,mode).x*.5f,row-size*.5f),
                      IM_COL32(247,248,250,255),mode);
        float inward=16*scale, arrow=4*scale;
        draw->AddTriangleFilled(ImVec2(start.x+inward-arrow,row),ImVec2(start.x+inward+arrow,row-arrow),
                                ImVec2(start.x+inward+arrow,row+arrow),accents[seat]);
        draw->AddTriangleFilled(ImVec2(end.x-inward+arrow,row),ImVec2(end.x-inward-arrow,row-arrow),
                                ImVec2(end.x-inward-arrow,row+arrow),accents[seat]);
    }
}
