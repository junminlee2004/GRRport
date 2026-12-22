do
local W,T,gi,gl,sl=_waitSandbox,_getTimeStep,debug.getinfo,debug.getlocal,debug.setlocal
local L,F=__fpsL,__fpsF
local C=setmetatable({},{__mode="k"})
function wait(n)
if n==nil then
local i=gi(2,"Sl")
local b=i and i.source and i.source:lower():match("([%w_]+)%.lua$")
local g=b and L:match(";"..b..":([%d:]*);")
if g and (":"..g):find(":"..i.currentline..":",1,true) then
local c=coroutine.running() or C
local m=(C[c] or 0)+0.5
while m>0 do W() m=m-30*T() end
C[c]=m
return
end
W()
if b=="sm22_b" and bship_data then bship_data.damage=60*T() end
local f=b and F[b..":"..i.currentline]
if f then
local d,x,j=60*T()-1,{},1
while true do local s=gl(2,j) if s==nil then break end x[s]=j j=j+1 end
for p=1,#f,2 do
local t,s=x[f[p]],f[p+1]
if type(s)=="string" then s=x[s] and select(2,gl(2,x[s])) end
if t and s then sl(2,t,select(2,gl(2,t))+d*s) end
end
end
return
end
while n>0 do W() n=n-30*T() end
end
end
