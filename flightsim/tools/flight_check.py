# flight record check: speed change along the path vs the forces
import csv,sys,math
rows=list(csv.DictReader(open(sys.argv[1])))
f=lambda r,k: float(r[k])
m=float(sys.argv[2]) if len(sys.argv)>2 else 27000.0
print(f"{len(rows)} rows, {f(rows[0],'t'):.1f}..{f(rows[-1],'t'):.1f} s")
step=max(1,len(rows)//40)
print("   t    alt_m   mach  speed  thr  rpm off  thrust_kN drag_kN  climb  dv_meas  dv_pred")
for i in range(1,len(rows)-1,step):
    a,b,c=rows[i-1],rows[i],rows[i+1]
    dt=f(c,'t')-f(a,'t')
    if dt<=0: continue
    meas=(f(c,'speed')-f(a,'speed'))/dt
    sp=max(f(b,'speed'),1)
    sg=f(b,'vel_y')/sp
    # thrust and drag act along the body / the path; near small aoa both ~ along the path
    aoa=math.radians(f(b,'aoa'))
    pred=(f(b,'thrust_n')*math.cos(aoa)-f(b,'drag_n'))/m-9.8*sg
    print(f"{f(b,'t'):6.1f} {f(b,'alt_m'):8.0f} {f(b,'mach'):5.2f} {f(b,'speed'):6.0f} {f(b,'throttle'):4.2f} {f(b,'rpm'):4.2f} {int(float(b['engines_off'])):3d} {f(b,'thrust_n')/1000:9.1f} {f(b,'drag_n')/1000:7.1f} {math.degrees(math.asin(max(-1,min(1,sg)))):6.1f} {meas:8.2f} {pred:8.2f}")
