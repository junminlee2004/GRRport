do
local G=getfenv(1)
local m=getmetatable(G) or {}
if not m.__fpsComic then
m.__fpsComic=1
local N,T,w=m.__newindex,_getTimeStep
local function pace(v)
local c=rawget(v,"startcount")
if c then
rawset(v,"startcount",nil)
setmetatable(v,{__index=function(_,q) if q=="startcount" then return c end end,
__newindex=function(u,q,x)
if q~="startcount" then return rawset(u,q,x) end
if x==c+1 then x=c+60*T() if c<5 and x>5 then x=5 end end
c=x
end})
end
end
m.__newindex=function(t,k,v)
if k=="gcd" and type(v)=="table" then
if ComicDemo and not w then
w=ComicDemo.getStableFrame
ComicDemo.getStableFrame=function(...) local r=w(...) if r then r=r*60*T() end return r end
end
pace(v)
end
if type(N)=="function" then N(t,k,v) elseif N then N[k]=v else rawset(t,k,v) end
end
setmetatable(G,m)
end
end
