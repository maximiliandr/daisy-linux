-- Daisy Video · input stays in the player's own window, no IPC server.
local mp=require('mp')
local language = os.getenv('LANGUAGE') or os.getenv('LC_ALL') or os.getenv('LC_MESSAGES') or os.getenv('LANG') or 'en'
local russian = language:lower():match('^ru') ~= nil
local assdraw=require('mp.assdraw')
local overlay=mp.create_osd_overlay('ass-events')
local shown=false
local timer=nil
local function clock(t)
    local s=math.floor(math.max(0,t or 0))
    return string.format('%d:%02d',math.floor(s/60),s%60)
end
local function size()
    local w,h=mp.get_osd_size()
    if not w or w<2 or not h or h<2 then return end
    local scale=math.min(w,h)/360
    local width=math.floor(w/scale+0.5)
    local height=math.floor(h/scale+0.5)
    return width,height,scale,math.floor((width-336)/2),height-146
end
local function paint()
    local w,h,scale,x,y=size()
    if not w or not shown then return end
    local a=assdraw.ass_new()
    local function pos(cx,cy,color,alpha)
        a:new_event()
        a:an(7)
        a:pos(x+cx,y+cy)
        a:append('{\\bord0\\shad0\\1c&H'..color..'&\\alpha&H'..(alpha or '00')..'&}')
    end
    local white,mint,gold='F7FBF0','C6E67C','60D0FF'
    local function rect(cx,cy,rw,rh,r,color,alpha)
        if rw<1 then return end
        pos(cx,cy,color,alpha)
        a:draw_start()
        a:round_rect_cw(0,0,rw,rh,r)
        a:draw_stop()
    end
    local function label(cx,cy,t,n,col)
        pos(cx,cy,col or white)
        a:append('{\\an5\\fnDejaVu Sans\\fs'..n..'\\b1}'..t)
    end
    rect(0,0,336,125,24,'2C2110','12')
    local cur=mp.get_property_number('time-pos',0)
    local dur=mp.get_property_number('duration',0)
    local f=math.max(0,math.min(1,cur/math.max(dur,.01)))
    local fps=mp.get_property_number('container-fps',0)
    label(44,23,clock(cur),15)
    label(292,23,clock(dur),15)
    label(168,23,fps>0 and (tostring(math.floor(fps+0.5))..(russian and ' кадр/с' or ' fps')) or 'Daisy',14,mint)
    rect(20,43,296,4,2,'705936')
    rect(20,43,math.max(4,f*296),4,2,mint)
    rect(14+f*296,39,12,12,6,gold)
    rect(142,61,52,52,26,mint)
    if mp.get_property_bool('pause',false) then
        pos(162,76,'2C2110')
        a:draw_start()
        a:move_to(0,0) a:line_to(18,11) a:line_to(0,22) a:line_to(0,0)
        a:draw_stop()
    else
        rect(160,77,5,20,2,'2C2110')
        rect(171,77,5,20,2,'2C2110')
    end
    label(35,87,'×',35)
    label(98,87,russian and '−5 с' or '−5 s',17)
    label(238,87,russian and '+5 с' or '+5 s',17)
    label(301,87,'↻',33,gold)
    overlay.res_x=w
    overlay.res_y=h
    overlay.data=a.text
    overlay:update()
end
local function hide()
    if timer then timer:kill() timer=nil end
    shown=false
    overlay:remove()
end
local function show(seconds)
    if timer then timer:kill() timer=nil end
    shown=true
    paint()
    if not mp.get_property_bool('pause',false) then timer=mp.add_timeout(seconds or 3,hide) end
end
local function touch(x,y)
    if not shown then show() return end
    if y<0 or y>125 or x<0 or x>336 then hide() return end
    if y<60 then
        local dur=mp.get_property_number('duration',0)
        if dur>0 then mp.commandv('seek',math.max(0,math.min(dur-0.1,(x-20)*dur/296)),'absolute+exact') end
    elseif x<66 then mp.commandv('quit') return
    elseif x<132 then mp.commandv('seek',-5,'relative+exact')
    elseif x<204 then mp.commandv('cycle','pause')
    elseif x<270 then mp.commandv('seek',5,'relative+exact')
    else mp.set_property_number('video-rotate',(mp.get_property_number('video-rotate',0)+90)%360) end
    show()
end
local function tap()
    local w,h,scale,x,y=size()
    if not w then return end
    local mx,my=mp.get_mouse_pos()
    if not mx or not my then show() return end
    touch(mx/scale-x,my/scale-y)
end
mp.add_forced_key_binding('MBTN_LEFT','daisy-tap',tap)
mp.add_forced_key_binding('MBTN_LEFT_DBL','daisy-double',tap)
mp.add_forced_key_binding('ESC','daisy-close',function() mp.commandv('quit') end)
mp.add_forced_key_binding('BS','daisy-back',function() mp.commandv('quit') end)
mp.add_forced_key_binding('r','daisy-turn',function()
    mp.set_property_number('video-rotate',(mp.get_property_number('video-rotate',0)+90)%360)
end)
mp.register_event('file-loaded',function() show(2.2) end)
mp.register_event('video-reconfig',paint)
mp.observe_property('pause','bool',function(_,v) if v or shown then show() end end)
mp.add_periodic_timer(.4,function() if shown and not mp.get_property_bool('pause',false) then paint() end end)
mp.register_event('shutdown',hide)
