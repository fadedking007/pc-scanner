import os,sys
MOD=os.path.join(os.path.dirname(os.path.abspath(__file__)),'../Source/BeamNG mod/lua/vehicle/extensions/auto/pcScannerDash.lua')
import lupa
from lupa import luajit21 as lj
L=lj.LuaRuntime(); print(L.lua_implementation)
L.execute(r'''
sent={}; nowdt=0.05
socket={udp=function() return {sendto=function(s,d,ip,p) sent[#sent+1]=d.." -> "..ip..":"..p end,close=function() end} end}
dmg={engine={}}; cb=nil
damageTracker={getDamage=function(g,n) return dmg[g] and (dmg[g][n] or false) or false end,registerDamageUpdateCallback=function(f) cb=f end}
electrics={values={maxrpm=7200,gearIndex=3,wheelspeed=26.82,rpm=6512.4,turboBoost=9,watertemp=91.4,fuel=0.5,oiltemp=99,throttle=1,brake=0.25,clutch=0,signal_L=1,engineRunning=1,parkingbrake=0,highbeam=0,oil=0,checkengine=0,lowfuel=0,lowpressure=0}}; beamstate={damage=12.7}
sensors={gx=0,gy=0,gz=-9.81,gx2=0,gy2=0,gz2=-9.81}
settings={getValue=function() return "imperial" end}
objectId=1234; v={data={information={name="Ibishu Covet|X"}}}
wheels={wheelCount=4,wheels={}}; for i=0,3 do wheels.wheels[i]={contactMaterialID1=4,contactMaterialID2=-1} end
obj={getRealdt=function() return nowdt end,getGroundSpeed=function() return 20 end,getGravity=function() return -9.81 end}
playerInfo={firstPlayerSeated=true}; logs={}; log=function(a,b,c) logs[#logs+1]=c end
''')
M=L.execute(open(MOD).read())
L.globals().M=M
r=lambda s:L.execute(s)
r('M.onExtensionLoaded(); for i=1,2 do M.updateGFX(0.05) end')
r('for i=0,3 do wheels.wheels[i].contactMaterialID1=-1 end for i=1,30 do M.updateGFX(0.05) end for i=0,3 do wheels.wheels[i].contactMaterialID1=2 end M.updateGFX(0.05) M.updateGFX(0.05)')
r('dmg.engine.radiatorLeak=true dmg.engine.headGasketDamaged=true cb({wheels={tireFL=true,brakeOverHeatFL=1,FR=true},powertrain={driveshaft=false}}) electrics.values.lowfuel=true M.updateGFX(0.05) M.updateGFX(0.05)')
r('dmg={engine={}} M.onReset() M.onReset() M.updateGFX(0.05) M.updateGFX(0.05)')
S=list(L.globals().sent.values()); D=[x for x in S if 'DRIVE' in x]; S=[x for x in S if 'DRIVE' not in x]; print(len(D),D[-1]); print(len(S)); [print(x) for x in (S[0],S[-3],S[-2],S[-1])]
r('playerInfo.firstPlayerSeated=false'); n=len(list(L.globals().sent.values())); r('for i=1,20 do M.updateGFX(0.05) end'); print('other cars quiet:',len(list(L.globals().sent.values()))==n)
r('playerInfo.firstPlayerSeated=true v=nil for i=1,9 do M.updateGFX(0.05) end'); print('fails quietly:',list(L.globals().logs.values()))

for setup in ('vehiclePath="/vehicles/covet/" v={data={information={name={"vehiclesData.covet.Name"}}}}','vehiclePath="/vehicles/bmw_m3/" v={data={information={name={a={b="BMW M3 GTR"}}}}}','vehiclePath="/vehicles/star_lander2/" v={data={information={name="vehiclesData.x.Name"}}}','v={vehicleDirectory="vehicles/zz/",data={}}','vehiclePath=nil v={data={information={name="Old Car"}}}'):
    r('sent={}; '+setup); M=L.execute(open(MOD).read()); L.globals().M=M
    r('M.onExtensionLoaded() for i=1,3 do M.updateGFX(0.05) end'); print([x.split('|')[3] for x in L.globals().sent.values() if 'NNER' in x][0])

r('sent={}; vehiclePath=nil v={data={information={name="Old Car"}}}; dmg={engine={}}'); M=L.execute(open(MOD).read()); L.globals().M=M; r('M.onExtensionLoaded()')
# Crashes have to be told apart from hard driving. The game smooths its numbers like this too.
r(r"""
function drive(secs,f)
  sent={}; nowdt=1/60; beamstate.damage=0; M.onReset(); local s={x=0,y=0,z=-9.81}
  local function go(t,x,y,z,dmg)
    sensors.gx,sensors.gy,sensors.gz=x*9.81,y*9.81,(z-1)*9.81; beamstate.damage=beamstate.damage+(dmg or 0)
    for k,v in pairs({x="gx",y="gy",z="gz"}) do s[k]=s[k]+(sensors[v]-s[k])*math.min(7/60,1); sensors[v.."2"]=s[k] end
    M.updateGFX(1/60)
  end
  for i=1,150 do go(0,0,0,0) end; sent={}
  for i=1,secs*60 do go(i/60,f(i/60)) end
  local hit,side,count=0,0,0
  for _,m in ipairs(sent) do local a,b,c,h=m:match("PCSCANDRIVE.*|(%-?%d+)|(%-?%d+)|(%-?%d+)|(%d+) %->"); if h then count=count+1; hit=math.max(hit,tonumber(h)); side=math.max(side,math.abs(tonumber(a))) end end
  return hit,side,count
end
math.randomseed(3) N=function(k) return (math.random()-0.5)*2*k end""")
D=L.globals().drive; bad=0
for name,want,f in (('hard corner, 1.6 g',False,'function(t) return math.min(t/0.25,1)*1.6,0,0 end'),
 ('race car corner, 4 g',False,'function(t) return math.min(t/0.5,1)*4,N(0.3),N(0.5) end'),
 ('slalom',False,'function(t) return 1.5*math.sin(t*5),0.3,0 end'),
 ('full brakes',False,'function(t) return 0,t>0.5 and 1.3 or 0,0 end'),
 ('launch',False,'function(t) return 0,-1.5*math.min(t/0.1,1),0 end'),
 ('bumpy road',False,'function(t) return N(0.6),N(0.6),N(2) end'),
 ('head-on crash',True,'function(t) if t>1 and t<1.12 then return 0,18,0,800 end return 0,0,0 end'),
 ('light bump into a wall',True,'function(t) if t>1 and t<1.08 then return 3.5,0,0,60 end return 0,0,0 end'),
 ('hard landing',True,'function(t) if t>1 and t<1.1 then return 0,0,8 end return 0,0,0 end')):
    hit,side,count=L.eval('drive(3,%s)'%f); ok=(hit>0)==want; bad+=not ok
    print('ok  ' if ok else 'FAIL',name,'-> crash %.1f g, side %.1f g, %d messages'%(hit/100,side/100,count))
print('still running:',not L.eval('#logs>1'))
if bad: sys.exit(1)
