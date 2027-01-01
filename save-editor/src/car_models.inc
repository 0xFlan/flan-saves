// Each garage model's own drawing: an approximation made by eye from the model's picture, not the game's model.
// "<base> key=value,..": base is a shape in kShapes (coupe sedan muscle sports super suv pickup van hatch wagon liftback
// cuv classic roadster boxtruck semi bus); the keys set that shape's fields (L W H R rimk tw ride belt hood deck af ar
// ua ub uc ud roofw crown rcrown shoulder nose tail taperF taperR hip flare wedge noseTop tailTop face doors bed van clad
// conv fins box=u,height,paint glass=u0,u1 pillars bpil) and the front and back (car3d.cpp Style):
//   fl / rl = x,y,w,h,skew,p,kind   the lamps (FrontLamp / RearLamp), in parts of the face's half width and height
//   drl=kind  fg=y,w,h,taper,p,kind,frame (GrilleKind; frame 0 none 1 chrome 2 black 3 paint)  fi=y,w,h,kind  fc=x,y,w,h,kind
//   rbar plf plr bump (1 black, 2 chrome) chrome roof badge scoop (1 bulge, 2 scoop, 3 twin) spare stripe
// A spec of "-" draws nothing (the car's picture is shown instead).
static const CarModelSpec kCarModels[] = {
    {0x8777ee43u, "hatch L=4.05 H=1.50 hood=0.78 rakeF=0.42 noseTop=0.14 bowF=0.6 rakeR=0.10 fl=0.60,0.70,0.30,0.09,0.035,4,0 drl=1 fg=0.50,0.30,0.07,-0.2,4,2,0 fi=0.18,0.70,0.10,0 fc=0.78,0.20,0.10,0.07,3"},   // Akane
    {0xa7ede74du, "sedan L=5.20 H=1.46 W=1.92 nose=0.16 tail=0.12 noseTop=0.16 tailTop=0.10 taperF=0.04 taperR=0.03 hip=0 flare=0 wedge=0 belt=0.94 hood=0.84 deck=0.94 ua=0.34 ub=0.45 uc=0.69 ud=0.79 fl=0.62,0.62,0.24,0.10,0,8,4 drl=0 fg=0.62,0.34,0.12,0,8,1,1 fi=-1 bump=1 chrome=1 rl=0.70,0.62,0.22,0.16,0,8,5 rbar=0"},   // '98 Stanier
    {0x04ce68acu, "muscle L=4.80 H=1.38 face=0 fl=0.66,0.70,0.26,0.10,0.02,4,0 drl=3 fg=0.55,0.52,0.16,-0.1,8,4,0 fi=0.18,0.60,0.08,1 scoop=1 rl=0.62,0.74,0.30,0.08,0,8,1 rbar=0"},   // Dominator
    {0xe2234987u, "muscle L=4.62 H=1.33 conv face=1 fl=0.78,0.62,0.11,0.13,0,2,1 fg=0.62,0.78,0.15,0,8,1,1 fi=-1 bump=2 chrome=1 rl=0.70,0.60,0.20,0.16,0,8,1 rbar=0"},   // '65 Dominator
    {0x23ca25f2u, "classic L=3.95 W=1.74 H=1.52 R=0.37 belt=1.02 hood=1 deck=0.95 ua=0.42 ub=0.56 uc=0.74 ud=0.80 roofw=0.64 nose=0.08 tail=0.30 noseTop=0.1 tailTop=0.30 doors=2 fl=0.84,0.82,0.13,0.15,0,2,1 fg=0.58,0.36,0.40,0.25,8,3,1 fi=-1 bump=0 chrome=1 rl=0.80,0.55,0.08,0.10,0,8,3 rbar=0"},   // '32 Hustler
    {0xf26ceff9u, "coupe L=4.50 H=1.26 wedge=0.14 hood=0.68 noseTop=0.24 nose=0.2 rakeF=0.30 ua=0.40 ub=0.52 uc=0.62 ud=0.93 fl=0.60,0.72,0.26,0.07,0,4,5 drl=0 fg=0,0 fi=0.24,0.50,0.05,0 bump=1 rl=0.66,0.68,0.28,0.11,0,4,0 rbar=1"},   // '82 Ruiner
    {0x3dee5edau, "hatch L=4.00 H=1.36 doors=2 nose=0.12 noseTop=0.16 ua=0.36 ub=0.48 uc=0.72 ud=0.97 fl=0.64,0.66,0.26,0.10,0,8,4 drl=0 fg=0.66,0.38,0.10,0,8,2,2 fi=-1 bump=1 clad rl=0.70,0.66,0.22,0.14,0,8,5 rbar=0"},   // '85 Blista
    {0x7836ce2fu, "coupe L=4.25 W=1.72 H=1.34 nose=0.1 tail=0.08 noseTop=0.14 tailTop=0.15 hood=0.7 deck=0.90 ua=0.34 ub=0.48 uc=0.66 ud=0.82 taperF=0.04 wedge=0.02 fl=0.60,0.66,0.28,0.09,0,8,4 drl=0 fg=0.66,0.40,0.08,0,8,2,2 fi=-1 bump=1 rl=0.66,0.66,0.26,0.13,0,8,5 rbar=1"},   // '85 Futo
    {0x0bba2261u, "coupe L=4.55 H=1.34 nose=0.18 noseTop=0.17 ua=0.36 ub=0.49 uc=0.66 ud=0.86 fl=0.62,0.68,0.28,0.08,0.01,8,4 drl=0 fg=0.62,0.40,0.06,0,8,1,2 fi=0.20,0.56,0.06,0 rl=0.62,0.66,0.16,0.15,0,2,2 rbar=0"},   // '90 Elegy
    {0x2a083060u, "roadster L=4.55 H=1.28 W=1.82 nose=0.22 noseTop=0.21 fl=0.62,0.72,0.26,0.07,0.02,4,5 drl=0 fg=0,0 fi=0.20,0.56,0.06,0 rl=0.5,0.70,0.5,0.05,0,4,4 rbar=0"},   // '90 Lasso
    {0x32f45821u, "coupe L=4.52 H=1.28 nose=0.2 tail=0.26 noseTop=0.22 tailTop=0.22 bowF=0.5 bowR=0.4 ua=0.38 ub=0.50 uc=0.62 ud=0.90 fl=0.62,0.72,0.26,0.07,0.02,4,3 drl=0 fg=0,0 fi=0.22,0.60,0.06,0 rl=0.5,0.70,0.5,0.06,0,4,4 rbar=0"},   // '93 Arcturus
    {0xd3be5f0cu, "coupe L=4.45 H=1.30 nose=0.2 noseTop=0.21 bowF=0.4 ua=0.38 ub=0.50 uc=0.64 ud=0.90 fl=0.64,0.70,0.24,0.08,0.02,4,0 drl=0 fg=0.30,0.40,0.08,0,4,0,0 fi=0.16,0.60,0.06,0 rl=0.66,0.70,0.24,0.08,0,4,0"},   // '97 Penumbra FF
    {0x28eab80fu, "coupe L=4.70 H=1.37 nose=0.2 noseTop=0.2 fl=0.66,0.70,0.26,0.08,0.03,4,0 drl=2 fg=0.40,0.40,0.32,-0.12,6,4,1 fi=0.12,0.66,0.05,0 fc=0.78,0.22,0.12,0.09,0 rl=0.68,0.72,0.24,0.08,0.012,4,0"},   // 8F Drafter
    {0xb8e2ae18u, "coupe L=4.85 H=1.36 nose=0.2 noseTop=0.21 bowF=0.3 fl=0.66,0.72,0.26,0.09,0.03,4,0 drl=1 fg=0.58,0.13,0.13,0.1,8,3,1 twin=1 fi=0.18,0.56,0.06,0 fc=0.78,0.22,0.12,0.07,0 rl=0.68,0.72,0.24,0.08,0.012,4,0"},   // APOC
    {0x8cf5cae1u, "coupe L=5.30 W=1.96 H=1.48 R=0.38 conv=1 belt=1.00 hood=0.86 deck=0.98 nose=0.12 tail=0.14 noseTop=0.18 ua=0.36 ub=0.50 uc=0.66 ud=0.82 wedge=0 fl=0.66,0.66,0.22,0.08,0,8,4 drl=1 fg=0.56,0.30,0.22,0,8,3,1 fi=0.16,0.60,0.05,0 chrome=1 rl=0.70,0.66,0.20,0.10,0,8,0 rbar=0"},   // Windsor Drop
    {0x68a5d1efu, "coupe L=4.45 H=1.40 nose=0.22 noseTop=0.19 flare=0.035 fl=0.64,0.70,0.26,0.09,0.03,4,0 drl=1 fg=0.56,0.13,0.11,0.1,8,3,2 twin=1 fi=0.18,0.40,0.08,0 fc=0.76,0.24,0.16,0.10,0 rl=0.68,0.72,0.24,0.08,0.012,4,0"},   // Cypher
    {0xe43c11e5u, "coupe L=4.66 H=1.36 nose=0.2 tail=0.24 noseTop=0.21 bowF=0.4 bowR=0.3 fl=0.64,0.70,0.26,0.09,0.04,4,0 drl=0 fg=0.42,0.34,0.20,-0.15,4,1,1 fi=0.16,0.60,0.06,0 rl=0.66,0.70,0.24,0.10,0.02,4,0"},   // FR36
    {0xe550775bu, "sports L=4.70 H=1.24 nose=0.2 noseTop=0.22 fl=0.66,0.72,0.24,0.07,0.03,4,3 drl=1 fg=0.40,0.40,0.22,-0.1,6,0,0 fi=0.16,0.60,0.06,0 fc=0.78,0.22,0.12,0.10,0 rl=0.5,0.72,0.5,0.05,0,4,4"},   // Paragon
    {0xe9805550u, "coupe L=4.50 H=1.36 nose=0.2 tail=0.22 noseTop=0.22 bowF=0.4 ua=0.37 ub=0.50 uc=0.64 ud=0.90 fl=0.62,0.72,0.28,0.09,0.04,4,0 drl=1 fg=0.42,0.30,0.08,0,4,0,0 fi=0.18,0.64,0.12,0 rl=0.66,0.72,0.24,0.08,0.012,4,0"},   // Penumbra
    {0xa42fc3a5u, "coupe L=4.70 H=1.38 nose=0.2 noseTop=0.21 fl=0.66,0.72,0.24,0.08,0.03,4,0 drl=1 fg=0.38,0.34,0.40,-0.25,6,4,1 fi=-1 fc=0.78,0.22,0.12,0.10,0 rl=0.66,0.72,0.26,0.08,0.012,4,0"},   // Vectre
    {0x34cfa6fau, "coupe L=4.60 H=1.34 nose=0.2 noseTop=0.21 fl=0.66,0.72,0.26,0.08,0.03,4,0 drl=1 fg=0.44,0.44,0.20,-0.1,6,1,1 fi=0.16,0.60,0.06,0 rl=0.68,0.72,0.24,0.08,0.012,4,0"},   // Schutzen
    {0x6827cf72u, "boxtruck L=6.80 W=2.40 H=2.60 fl=0.80,0.56,0.12,0.08,0,8,4 drl=0 fg=0.50,0.56,0.36,0,8,4,1 fi=-1 bump=2 box=0.32,3.50,0"},   // '99 Stockade
    {0x45d56adau, "boxtruck L=6.60 W=2.30 H=2.70 ride=0.40 R=0.40 belt=1.28 hood=1.15 ua=0.12 ub=0.20 uc=0.30 ud=0.31 nose=0.14 noseTop=0.14 fl=0.76,0.66,0.16,0.10,0,8,4 fg=0.60,0.44,0.18,0,8,1,1 bump=1 box=0.32,3.00,0"},   // Ambulance
    {0xd09e6bcdu, "boxtruck L=7.20 W=2.40 H=2.85 fl=0.80,0.56,0.12,0.08,0,8,4 fg=0.50,0.56,0.36,0,8,5,1 bump=1 box=0.33,3.10,0"},   // Ambulance
    {0x5a9ec131u, "boxtruck L=7.00 W=2.50 H=2.90 R=0.58 ride=0.85 belt=1.75 hood=1.70 fl=0.80,0.56,0.10,0.06,0,8,4 fg=0.50,0.60,0.38,0,8,4,2 bump=1 box=0.36,3.00,1"},   // Brigade
    {0xf0e46aeeu, "-"},   // Garda
    {0xb822a1aau, "boxtruck L=6.40 W=2.40 H=2.70 R=0.48 fl=0.80,0.56,0.12,0.07,0,8,4 fg=0.50,0.60,0.36,0,8,4,2 bump=1 box=0.33,2.80,1"},   // Police Riot
    {0x65bca221u, "boxtruck L=9.50 W=2.50 H=3.00 R=0.52 ride=0.62 hood=1.60 belt=1.62 ua=0.02 ub=0.07 uc=0.24 ud=0.26 nose=0.08 noseTop=0.10 fl=0.80,0.40,0.12,0.07,0,8,4 fg=0.40,0.52,0.20,0,8,4,1 bump=2 chrome=1 box=0.28,2.80,1"},   // Pumper
    {0x843b73deu, "-"},   // Industrial
    {0x0bee388du, "-"},   // Excavator
    {0x7074f39du, "-"},   // Bulldozer
    {0x810369e2u, "-"},   // Dump
    {0x375e35b9u, "-"},   // Furrow
    {0xd80f4a44u, "suv L=4.80 W=2.15 H=1.86 R=0.42 ride=0.42 belt=1.32 hood=1.18 ua=0.30 ub=0.42 uc=0.88 ud=0.97 nose=0.06 tail=0.04 noseTop=0.08 roofw=0.82 fl=0.7,0.62,0.1,0.13,0,2,1 fg=0.6,0.56,0.41,0,8,3,3 bump=1 clad=0"},   // '92 Patriot
    {0x2189d250u, "-"},   // APC
    {0x2f03547bu, "-"},   // Buzzard
    {0xfcfcb68bu, "-"},   // Cargobob
    {0xb39b0ae6u, "-"},   // LAZER
    {0x2ea68690u, "-"},   // Rhino
    {0x45990315u, "-"},   // Ridgway
    {0xa09e15fdu, "-"},   // Valkyrie
    {0x00e83c17u, "classic L=5.20 W=2.00 H=1.50 belt=0.98 hood=0.92 deck=0.90 nose=0.2 tail=0.30 noseTop=0.14 tailTop=0.30 bowF=0.6 bowR=0.6 ua=0.38 ub=0.48 uc=0.66 ud=0.76 doors=2 fl=0.78,0.74,0.12,0.13,0,2,1 fg=0.50,0.60,0.14,0,8,1,1 fi=-1 bump=2 chrome=1 rl=0.78,0.70,0.08,0.12,0,8,3"},   // '50 Hermes
    {0x0443b4f4u, "pickup L=5.00 W=1.95 H=1.80 belt=1.10 hood=1.08 nose=0.18 noseTop=0.2 bowF=0.5 clad=0 fl=0.8,0.7,0.12,0.169,0,2,1 fg=0.55,0.66,0.24,0,8,5,1 bump=2 chrome=1"},   // '55 Bobcat 500
    {0x2bd3b846u, "classic L=5.25 W=2.00 H=1.48 belt=0.96 hood=0.92 deck=0.92 fins=0.05 nose=0.14 noseTop=0.14 ua=0.37 ub=0.48 uc=0.68 ud=0.78 fl=0.82,0.72,0.12,0.13,0,2,1 fg=0.56,0.62,0.14,0,8,5,1 bump=2 chrome=1 stripe=1 rl=0.82,0.70,0.08,0.15,0,8,1"},   // '55 Stanier
    {0x2b7f9de3u, "pickup L=4.90 W=1.95 H=1.60 ride=0.18 belt=0.98 hood=0.96 nose=0.18 noseTop=0.14 bowF=0.5 clad=0 fl=0.8,0.7,0.12,0.169,0,2,1 fg=0.55,0.66,0.24,0,8,5,1 bump=2 chrome=1"},   // '56 Slamvan
    {0xfa9d4065u, "classic L=5.60 W=2.02 H=1.40 fins=0.10 belt=0.92 hood=0.88 deck=0.90 tail=0.18 tailTop=0.08 fl=0.78,0.70,0.14,0.10,0,2,2 fg=0.56,0.70,0.12,0,8,5,1 bump=2 chrome=1 stripe=1 rl=0.80,0.62,0.10,0.10,0,2,2"},   // '59 Devanity
    {0x3c4e2113u, "sports L=4.45 H=1.24 nose=0.2 noseTop=0.24 bowF=0.6 tail=0.18 hood=0.68 fl=0.66,0.76,0.24,0.05,0,4,5 drl=0 fg=0.22,0.36,0.06,0,4,1,0 fi=-1 bump=2 chrome=1 rl=0.66,0.70,0.12,0.10,0,2,2 rbar=0"},   // '64 Coquette
    {0xd756460cu, "classic L=5.40 H=1.36 ride=0.10 conv=1 doors=2 fl=0.62,0.66,0.14,0.10,0,2,2 fg=0.66,0.86,0.15,0,8,1,1 fi=-1 bump=2 chrome=1 rl=0.72,0.64,0.20,0.12,0,8,0"},   // '65 Buccaneer
    {0x14d69010u, "classic L=5.40 H=1.38 doors=2 fl=0.62,0.66,0.14,0.10,0,2,2 fg=0.66,0.86,0.15,0,8,5,1 fi=-1 bump=2 chrome=1 stripe=1 rl=0.70,0.64,0.22,0.12,0,8,0"},   // '65 Chino
    {0x59b35f0cu, "muscle L=5.20 H=1.34 nose=0.1 tail=0.08 noseTop=0.14 ub=0.56 uc=0.70 ud=0.90 fl=0.66,0.66,0.16,0.10,0,8,6 fg=0.66,0.86,0.15,0,8,5,1 fi=-1 bump=2 chrome=1 rl=0.5,0.66,0.5,0.14,0,8,1"},   // '67 Transgressor
    {0x6f946279u, "pickup L=5.20 W=2.00 H=1.70 belt=1.08 hood=1.06 clad=0 fl=0.78,0.66,0.1,0.13,0,2,1 fg=0.62,0.66,0.24,0,8,1,1 bump=2 chrome=1 rl=0.86,0.62,0.08,0.14,0,8,1"},   // '67 Yosemite
    {0xa6a7128au, "muscle L=4.75 H=1.32 conv=1 fl=0.70,0.66,0.12,0.12,0,2,1 fg=0.64,0.84,0.17,0,8,5,1 fi=-1 bump=2 chrome=1 rl=0.70,0.68,0.22,0.10,0,8,0"},   // '68 Stallion
    {0x817afaadu, "muscle L=5.05 H=1.34 fl=0.66,0.66,0.13,0.12,0,2,2 fg=0.66,0.86,0.16,0,8,0,2 fi=-1 bump=2 chrome=1 rl=0.5,0.66,0.5,0.12,0,8,0"},   // '69 Gauntlet Custom
    {0xcb84df29u, "muscle L=5.00 H=1.32 bed=1 hood=0.88 ub=0.48 uc=0.56 ud=0.60 fl=0.66,0.66,0.13,0.12,0,2,2 fg=0.64,0.86,0.16,0,8,0,1 fi=-1 bump=2 chrome=1 rl=0.72,0.66,0.18,0.12,0,8,0"},   // '70 Ganado
    {0x4c3fff49u, "muscle L=4.80 H=1.28 nose=0.16 noseTop=0.14 fl=0.60,0.66,0.13,0.13,0,2,1 fg=0.60,0.30,0.18,0,8,0,1 fi=0.22,0.50,0.08,0 bump=2 chrome=1 rl=0.62,0.66,0.28,0.10,0,8,0"},   // '72 Deviant
    {0x59e0fbf3u, "muscle L=5.20 H=1.36 bed=1 hood=0.9 ub=0.46 uc=0.56 ud=0.60 fl=0.62,0.66,0.13,0.12,0,2,2 fg=0.66,0.86,0.15,0,8,1,1 fi=-1 bump=2 chrome=1 rl=0.72,0.62,0.20,0.12,0,8,0"},   // '72 Picador
    {0x56d42971u, "muscle L=5.20 H=1.34 roof=1 fl=0.64,0.66,0.13,0.12,0,2,2 fg=0.66,0.86,0.15,0,8,4,1 fi=-1 bump=2 chrome=1 rl=0.70,0.60,0.22,0.12,0,8,0"},   // '72 Tulip
    {0xfd128dfdu, "muscle L=4.90 H=1.34 fl=0.66,0.66,0.13,0.12,0,2,1 fg=0.66,0.86,0.15,0,8,5,1 fi=-1 bump=2 chrome=1 rl=0.70,0.62,0.22,0.12,0,8,5"},   // '74 Vamos
    {0x81634188u, "classic L=5.70 W=2.02 H=1.38 conv=1 fl=0.70,0.66,0.14,0.12,0,8,6 fg=0.62,0.58,0.22,0,8,3,1 fi=-1 bump=2 chrome=1 rl=0.76,0.60,0.18,0.12,0,8,5"},   // '77 Manana
    {0x831a21d5u, "muscle L=5.05 H=1.28 nose=0.2 noseTop=0.16 bowF=0.3 scoop=1 fl=0.66,0.62,0.14,0.08,0,8,6 fg=0.50,0.18,0.10,0,8,4,2 twin=1 fi=0.22,0.60,0.05,0 bump=0 rl=0.5,0.66,0.5,0.14,0,8,0"},   // '77 Phoenix
    {0x1004eda4u, "classic L=5.10 H=1.40 doors=2 ua=0.37 ub=0.47 uc=0.67 ud=0.74 nose=0.06 noseTop=0.05 tail=0.05 tailTop=0.05 fl=0.66,0.64,0.16,0.13,0,6,6 fg=0.62,0.54,0.17,0,6,5,1 fi=-1 bump=2 chrome=1 stripe=1 rl=0.66,0.56,0.30,0.16,0,6,5"},   // '78 Tulip M-100
    {0x196f9418u, "muscle L=4.70 H=1.38 face=0 nose=0.22 noseTop=0.18 fl=0.64,0.70,0.24,0.10,0.02,4,4 drl=0 fg=0.50,0.40,0.14,-0.1,8,4,0 fi=0.18,0.56,0.08,0 fc=0.76,0.24,0.10,0.08,3 rl=0.66,0.70,0.14,0.16,0,4,1 rbar=0"},   // Dominator ASP
    {0xe5b3aca1u, "muscle soft L=4.80 H=1.36 face=0 nose=0.2 noseTop=0.19 fl=0.64,0.72,0.26,0.08,0.03,4,3 drl=3 fg=0.45,0.58,0.20,-0.12,6,2,1 fi=0.14,0.62,0.07,0 rl=0.66,0.70,0.17,0.12,0,6,6 rbar=0"},   // Dominator GT
    {0x734c5e50u, "muscle L=5.02 W=2.00 H=1.42 face=0 flare=0.05 nose=0.14 noseTop=0.14 fl=0.70,0.66,0.12,0.11,0,2,1 drl=4 fg=0.60,0.86,0.18,0,8,0,2 fi=0.20,0.60,0.10,0 rl=0.5,0.70,0.5,0.08,0,8,4 rbar=0"},   // Gauntlet Hellfire
    {0x1635c007u, "muscle L=4.85 H=1.36 face=0 nose=0.2 noseTop=0.17 scoop=1 fl=0.66,0.70,0.24,0.08,0.02,4,3 drl=1 fg=0.56,0.62,0.12,0,6,0,0 fi=0.22,0.66,0.16,0 rl=0.66,0.72,0.24,0.09,0,4,0 rbar=0"},   // Vigero ZX
    {0x49863e9cu, "pickup L=5.60 W=2.60 H=2.90 R=0.82 rimk=0.40 tw=0.50 ride=1.05 belt=1.90 hood=1.80 deck=1.86 ua=0.27 ub=0.35 uc=0.52 ud=0.54 fl=0.74,0.62,0.18,0.104,0,8,4 fg=0.6,0.58,0.3,0,8,2,1 bump=2"},   // '20 Marshall
    {0xfe6d9e0bu, "muscle L=4.70 H=1.60 R=0.50 rimk=0.50 tw=0.36 ride=0.52 belt=1.20 hood=1.12 deck=1.18 fl=0.70,0.66,0.12,0.12,0,2,1 fg=0.62,0.80,0.17,0,8,5,1 fi=-1 bump=1 rl=0.70,0.68,0.22,0.10,0,8,0 rbar=0"},   // '67 Dominator Buggy
    {0x194c4397u, "-"},   // Blast
    {0x185e2ff3u, "-"},   // Outlaw
    {0x12516aecu, "-"},   // Swamp Blaster
    {0x8e08ec82u, "pickup L=6.00 W=2.40 H=2.60 R=0.58 ride=0.70 belt=1.55 hood=1.50 deck=1.50 ua=0.20 ub=0.26 uc=0.40 ud=0.42 roofw=0.86 nose=0.06 noseTop=0.06 fl=0.78,0.62,0.1,0.104,0,8,4 fg=0.55,0.66,0.41,0,8,4,2 bump=1"},   // Wastelander
    {0x6e7590fcu, "pickup L=6.00 W=2.05 H=1.95 belt=1.22 hood=1.20 ub=0.33 uc=0.44 ud=0.46 nose=0.10 noseTop=0.10 clad=0 fl=0.82,0.62,0.09,0.13,0,2,1 fg=0.6,0.66,0.3,0,8,1,1 bump=2 chrome=1 roof=0"},   // '70 Reclaimer Tow
    {0xa5be6c3cu, "pickup L=5.50 W=2.02 H=1.92 clad=0 fl=0.72,0.66,0.18,0.156,0,8,4 fg=0.6,0.63,0.32,0,8,4,1 bump=2 chrome=1"},   // '95 Bison
    {0x48434af0u, "sedan L=5.10 W=1.92 H=1.46 belt=1.00 hood=0.84 fl=0.70,0.72,0.24,0.07,0.03,4,3 drl=3 fg=0.50,0.52,0.14,0,6,0,0 fi=0.18,0.70,0.08,0 rl=0.5,0.74,0.5,0.06,0,4,4 rbar=0"},   // Police Buffalo
    {0x79fbb0c5u, "sedan L=5.40 W=1.96 H=1.46 belt=0.96 hood=0.82 nose=0.14 tail=0.12 noseTop=0.12 ua=0.34 ub=0.45 uc=0.68 ud=0.79 fl=0.66,0.66,0.22,0.09,0,8,4 drl=0 fg=0.58,0.34,0.14,0,8,3,1 fi=-1 chrome=1 rl=0.72,0.62,0.18,0.15,0,8,5 rbar=0"},   // Police Cruiser
    {0x7fc98542u, "sedan L=5.10 W=1.94 H=1.52 belt=1.02 hood=0.88 fl=0.66,0.72,0.26,0.08,0.03,4,0 drl=1 fg=0.50,0.40,0.12,0,8,2,1 fi=0.18,0.66,0.10,0 rl=0.70,0.72,0.24,0.08,0.01,4,0"},   // Police Lowline
    {0x9d45fc69u, "suv L=5.05 W=2.00 H=1.78 face=0 ride=0.26 fl=0.68,0.70,0.24,0.08,0.02,4,0 drl=1 fg=0.50,0.50,0.20,-0.1,8,2,2 fi=0.18,0.66,0.10,0 rl=0.70,0.72,0.22,0.08,0,4,0"},   // Police Montagne
    {0xb9ab1496u, "pickup L=5.50 W=2.05 H=1.95 belt=1.22 hood=1.20 ub=0.33 uc=0.44 ud=0.46 nose=0.10 noseTop=0.10 clad=0 fl=0.82,0.62,0.09,0.13,0,2,1 fg=0.6,0.66,0.3,0,8,1,1 bump=2 chrome=1"},   // '70 Reclaimer
    {0x62d848c4u, "pickup L=4.70 W=1.70 H=1.62 R=0.35 belt=1.00 hood=0.98 deck=1.00 ub=0.34 uc=0.46 ud=0.48 clad=0 fl=0.74,0.66,0.16,0.117,0,8,4 fg=0.62,0.54,0.22,0,8,2,2 bump=1"},   // '81 Walton
    {0x3fc5d440u, "pickup L=5.90 W=2.02 H=1.86 belt=1.16 hood=1.14 ub=0.33 uc=0.48 ud=0.50 nose=0.08 noseTop=0.08 clad=0 fl=0.76,0.66,0.14,0.156,0,8,6 fg=0.62,0.66,0.3,0,8,4,1 bump=2 chrome=1"},   // '84 Bobcat XL
    {0xb802dd46u, "pickup L=4.60 W=1.80 H=1.85 R=0.42 ride=0.42 belt=1.14 hood=1.12 ub=0.36 uc=0.52 ud=0.54 clad=0 fl=0.7,0.66,0.12,0.13,0,2,1 fg=0.62,0.56,0.27,0,8,3,2 bump=1"},   // '84 Rebel
    {0x52db01e0u, "pickup L=5.00 W=2.00 H=1.90 R=0.42 ride=0.42 belt=1.16 hood=1.14 ub=0.33 uc=0.62 ud=0.98 nose=0.08 noseTop=0.08 clad=0 bed=0 fl=0.76,0.64,0.15,0.156,0,8,6 fg=0.62,0.66,0.3,0,8,4,1 bump=2 chrome=1 roof=1"},   // '86 Rancher
    {0xab092c04u, "pickup L=5.60 W=2.02 H=1.92 clad=0 ub=0.33 uc=0.46 ud=0.48 fl=0.72,0.66,0.18,0.156,0,8,4 fg=0.6,0.63,0.35,0,8,4,1 bump=2 chrome=1"},   // '95 Bison 900
    {0xfefd644fu, "pickup L=5.80 W=2.05 H=1.98 ub=0.33 uc=0.55 ud=0.57 fl=0.74,0.68,0.18,0.156,0.02,4,4 fg=0.58,0.65,0.41,0,8,4,1 bump=2 chrome=1"},   // Bison
    {0x17b17bf8u, "pickup L=5.90 W=2.08 H=1.98 ub=0.33 uc=0.55 ud=0.57 fl=0.74,0.7,0.2,0.117,0.02,4,0 drl=2 fg=0.56,0.65,0.41,0,8,1,1 bump=2 chrome=1"},   // Bison 1800
    {0x50a8bee2u, "pickup L=6.30 W=2.10 H=2.02 ub=0.31 uc=0.51 ud=0.53 fl=0.74,0.7,0.2,0.13,0.02,4,4 drl=2 fg=0.56,0.66,0.42,0,8,4,2 bump=2 chrome=1"},   // Bison 3800
    {0xf3a5f200u, "pickup L=5.90 W=2.20 H=2.00 R=0.45 rimk=0.58 ride=0.50 flare=0.08 ua=0.28 ub=0.37 uc=0.62 ud=0.645 fl=0.74,0.7,0.2,0.104,0.02,4,3 drl=1 fg=0.6,0.65,0.32,0,8,4,2 bump=1 scoop=2"},   // Caracara 4x4
    {0x28b67acau, "pickup L=5.80 W=2.05 H=1.98 ub=0.33 uc=0.55 ud=0.57 fl=0.74,0.68,0.18,0.156,0.02,4,4 fg=0.6,0.6,0.35,0,8,2,1 bump=1"},   // Contender
    {0x4e393796u, "pickup L=5.80 W=2.04 H=1.96 ub=0.33 uc=0.55 ud=0.57 fl=0.74,0.68,0.18,0.156,0.02,4,4 fg=0.6,0.63,0.35,0,8,2,1 bump=2 chrome=1"},   // Montagne Pickup
    {0x39dd8bb8u, "pickup L=5.40 W=1.96 H=1.86 ub=0.34 uc=0.56 ud=0.58 fl=0.72,0.7,0.2,0.104,0.03,4,0 drl=2 fg=0.56,0.56,0.3,0,8,5,2 bump=1"},   // Reclaimer
    {0xa4a4e453u, "pickup L=4.90 W=2.00 H=1.92 R=0.42 ride=0.42 ub=0.34 uc=0.48 ud=0.50 nose=0.08 noseTop=0.08 fl=0.78,0.66,0.08,0.143,0,2,1 fg=0.62,0.66,0.24,0,8,2,3 bump=2"},   // Riata
    {0xddc0337eu, "pickup L=6.20 W=2.10 H=2.02 ub=0.31 uc=0.52 ud=0.54 nose=0.08 noseTop=0.10 fl=0.76,0.66,0.16,0.182,0,8,4 fg=0.6,0.65,0.41,0,8,2,1 bump=2 chrome=1"},   // Sandking XL
    {0x5255a737u, "pickup L=6.30 W=2.10 H=2.04 ub=0.31 uc=0.52 ud=0.54 nose=0.08 noseTop=0.10 fl=0.76,0.68,0.18,0.156,0,8,4 drl=2 fg=0.6,0.66,0.42,0,8,4,1 bump=2 chrome=1"},   // Sandking XT
    {0x8ef5e388u, "pickup L=5.60 W=2.00 H=1.90 ub=0.33 uc=0.50 ud=0.52 fl=0.74,0.68,0.2,0.156,0.02,4,4 fg=0.6,0.56,0.3,0,8,1,1 bump=2"},   // Yosemite 1500
    {0x457926d1u, "suv L=4.40 W=1.86 H=1.86 ride=0.36 belt=1.12 hood=1.10 ua=0.30 ub=0.40 uc=0.93 ud=0.98 nose=0.06 tail=0.04 noseTop=0.06 roofw=0.82 fl=0.78,0.64,0.08,0.143,0,2,1 fg=0.62,0.66,0.22,0,8,2,3 bump=2 clad=0 spare=0"},   // '70 Riata
    {0xcf37bcc3u, "pickup L=4.40 W=1.80 H=1.85 R=0.42 ride=0.42 belt=1.08 hood=1.06 ub=0.38 uc=0.58 ud=0.60 nose=0.06 noseTop=0.06 clad=0 fl=0.7,0.62,0.1,0.13,0,2,1 fg=0.6,0.47,0.3,0,8,3,3 bump=1"},   // '82 Crawler
    {0xea6a047fu, "suv L=4.30 W=1.86 H=1.86 ride=0.34 doors=2 belt=1.10 hood=1.08 ua=0.30 ub=0.40 uc=0.90 ud=0.97 nose=0.08 noseTop=0.08 fl=0.72,0.64,0.16,0.13,0,8,4 fg=0.62,0.49,0.22,0,8,2,2 bump=1 spare=1"},   // '95 Hellion
    {0xfdaebf27u, "suv L=5.30 W=2.02 H=1.86 face=0 fl=0.70,0.70,0.24,0.08,0.02,4,0 drl=2 fg=0.56,0.56,0.22,0,8,1,1 fi=0.18,0.60,0.08,0 rl=0.76,0.70,0.16,0.12,0,8,1 roof=0"},   // Aleutian
    {0xe8ee6ce3u, "cuv L=4.70 H=1.70 fl=0.66,0.70,0.26,0.08,0.03,4,0 drl=2 fg=0.44,0.56,0.24,-0.1,8,2,2 fi=0.14,0.60,0.08,0 rl=0.70,0.72,0.24,0.08,0,4,0"},   // Allander
    {0x258c9364u, "cuv L=4.70 H=1.62 fl=0.66,0.72,0.26,0.09,0.04,4,0 drl=1 fg=0.42,0.56,0.22,-0.1,6,0,0 fi=-1 fc=0.78,0.24,0.14,0.10,0 rl=0.5,0.74,0.5,0.06,0,4,4"},   // Astron
    {0x08852855u, "suv L=4.98 W=1.98 H=1.78 face=0 fl=0.68,0.72,0.26,0.08,0.02,4,4 drl=1 fg=0.56,0.56,0.16,0,8,4,0 fi=0.18,0.60,0.08,0 rl=0.70,0.72,0.22,0.08,0,4,0 clad=0"},   // Baller
    {0xcc8a305cu, "suv L=5.10 W=2.00 H=1.80 face=0 fl=0.70,0.74,0.24,0.06,0.02,4,3 drl=1 fg=0.56,0.56,0.14,0,8,4,0 fi=0.18,0.60,0.08,0 rl=0.5,0.74,0.5,0.05,0,4,4 clad=0"},   // Baller ST-D
    {0xc29f8f4eu, "suv L=5.40 W=2.06 H=1.92 belt=1.20 hood=1.12 nose=0.10 noseTop=0.14 fl=0.78,0.66,0.12,0.208,0,8,4 drl=4 fg=0.56,0.65,0.42,0,8,4,1 fi=-1 rl=0.86,0.66,0.07,0.24,0,8,1 bump=2 clad=0"},   // Cavalcade XL
    {0xd2389392u, "wagon L=5.20 W=1.92 H=1.52 face=1 fl=0.70,0.66,0.18,0.10,0,8,4 fg=0.62,0.50,0.14,0,8,1,1 fi=-1 bump=2 chrome=1 roof=0"},   // Dorado '00
    {0x462fe277u, "suv L=4.70 W=1.94 H=1.98 ride=0.30 belt=1.18 hood=1.14 ua=0.30 ub=0.38 uc=0.92 ud=0.98 nose=0.04 tail=0.03 noseTop=0.05 tailTop=0.04 roofw=0.88 crown=0.005 rcrown=0.01 taperF=0.0 fl=0.76,0.66,0.08,0.143,0,2,1 fg=0.62,0.63,0.3,0,8,2,1 bump=1 spare=1 clad=0"},   // Dubsta
    {0x9628879cu, "suv L=5.60 W=2.04 H=1.94 belt=1.20 hood=1.14 nose=0.10 noseTop=0.12 fl=0.76,0.66,0.16,0.156,0,8,4 fg=0.58,0.65,0.41,0,8,2,1 fi=-1 bump=1 clad=0 roof=0"},   // Granger
    {0x1677cbb9u, "suv L=5.70 W=2.06 H=1.94 belt=1.20 hood=1.14 nose=0.10 noseTop=0.12 fl=0.76,0.7,0.18,0.104,0.02,4,4 drl=2 fg=0.56,0.63,0.42,0,8,4,1 fi=-1 bump=2 chrome=1 clad=0 roof=0"},   // Granger 3600LX
    {0xd7c7b446u, "suv L=5.10 W=2.00 H=1.80 face=0 fl=0.70,0.72,0.24,0.07,0.03,4,3 drl=3 fg=0.52,0.56,0.16,0,6,0,0 fi=0.18,0.70,0.10,0 rl=0.5,0.74,0.5,0.06,0,4,4 clad=0"},   // Gresley XT
    {0x1b8165d3u, "suv L=5.40 W=2.04 H=1.86 face=0 fl=0.70,0.70,0.22,0.06,0.02,4,3 drl=1 fg=0.54,0.36,0.34,0,8,3,1 fi=0.18,0.56,0.08,0 rl=0.82,0.66,0.08,0.24,0,8,1 bump=0 clad=0"},   // Jubilee
    {0xf8c2e0e7u, "pickup L=5.60 W=2.30 H=2.10 R=0.50 ride=0.50 flare=0.08 belt=1.36 hood=1.32 ub=0.34 uc=0.56 ud=0.58 nose=0.06 noseTop=0.08 fl=0.78,0.66,0.1,0.117,0,8,4 fg=0.6,0.66,0.35,0,8,4,2 bump=1"},   // Kamacho
    {0xce0b9f22u, "suv L=5.40 W=2.04 H=1.92 belt=1.20 hood=1.14 nose=0.10 noseTop=0.12 fl=0.76,0.7,0.18,0.078,0.02,4,3 drl=1 fg=0.56,0.63,0.41,0,8,1,1 fi=-1 bump=2 chrome=1 clad=0"},   // Landstalker XL
    {0x36848602u, "suv L=4.50 W=1.90 H=1.86 ride=0.34 belt=1.10 hood=1.06 ua=0.30 ub=0.40 uc=0.90 ud=0.98 nose=0.05 tail=0.04 noseTop=0.06 roofw=0.86 fl=0.78,0.64,0.09,0.143,0,2,1 fg=0.6,0.58,0.32,0,8,3,3 bump=1 spare=1"},   // Mesa
    {0xe1b7c320u, "suv L=5.05 W=2.00 H=1.78 face=0 ride=0.26 fl=0.68,0.70,0.24,0.08,0.02,4,0 drl=1 fg=0.50,0.50,0.20,-0.1,8,2,2 fi=0.18,0.66,0.10,0 rl=0.70,0.72,0.22,0.08,0,4,0 roof=0"},   // Montagne
    {0x16c43d15u, "suv L=4.80 W=1.86 H=1.78 fl=0.72,0.66,0.18,0.13,0,8,4 fg=0.6,0.52,0.22,0,8,2,1 bump=1 clad=1"},   // Montagne XL
    {0xd77e5276u, "cuv L=4.95 W=1.98 H=1.74 fl=0.66,0.70,0.26,0.07,0.03,4,0 drl=2 fg=0.48,0.14,0.18,0,8,3,1 twin=1 fi=0.16,0.60,0.08,0 rl=0.70,0.72,0.24,0.08,0,4,0 clad=0"},   // Rebla GTS
    {0xba5334acu, "cuv L=5.00 W=2.00 H=1.66 fl=0.66,0.72,0.26,0.06,0.04,4,3 drl=1 fg=0.42,0.50,0.22,-0.1,6,0,0 fi=-1 fc=0.78,0.24,0.14,0.10,0 rl=0.5,0.74,0.5,0.05,0,4,4 clad=0"},   // Toros
    {0x47bbcf2eu, "suv L=4.90 W=1.98 H=1.76 face=0 fl=0.66,0.72,0.24,0.08,0.03,4,0 drl=1 fg=0.50,0.14,0.16,0,8,3,1 twin=1 fi=0.18,0.60,0.08,0 rl=0.68,0.72,0.24,0.08,0,4,0 clad=0"},   // XLS
    {0xedd516c6u, "sedan L=5.05 W=1.90 H=1.48 belt=1.00 hood=0.86 nose=0.14 noseTop=0.12 fl=0.66,0.68,0.22,0.10,0,8,4 drl=0 fg=0.52,0.40,0.16,0,8,5,1 fi=0.18,0.66,0.08,0 rl=0.66,0.70,0.24,0.10,0,8,5"},   // '07 Buffalo
    {0x36f2d2cfu, "sedan L=5.10 W=1.92 H=1.46 belt=1.00 hood=0.86 fl=0.70,0.72,0.24,0.07,0.03,4,3 drl=3 fg=0.50,0.52,0.14,0,6,0,0 fi=0.18,0.70,0.10,0 rl=0.5,0.74,0.5,0.06,0,4,4 rbar=0"},   // '19 Buffalo
    {0x8a6354b8u, "sedan L=5.10 W=1.90 H=1.48 fl=0.66,0.72,0.26,0.08,0.03,4,0 drl=1 fg=0.50,0.44,0.12,0,8,1,1 fi=0.18,0.60,0.08,0 rl=0.68,0.72,0.24,0.08,0.01,4,0"},   // '20 Impaler
    {0xcc891febu, "classic L=5.40 W=1.98 H=1.44 fins=0.06 fl=0.70,0.62,0.14,0.10,0,2,2 fg=0.60,0.86,0.15,0,8,5,1 fi=-1 bump=2 chrome=1 stripe=1 rl=0.76,0.62,0.12,0.12,0,2,3"},   // '61 Sungrazer
    {0x615872f5u, "classic L=5.60 W=2.02 H=1.44 fl=0.66,0.66,0.13,0.11,0,2,2 fg=0.66,0.86,0.15,0,8,4,1 fi=-1 bump=2 chrome=1 roof=1 rl=0.72,0.60,0.22,0.12,0,8,0"},   // '71 Parkland
    {0xf55d2f7au, "classic L=5.30 W=1.94 H=1.40 fl=0.66,0.66,0.16,0.11,0,8,6 fg=0.62,0.56,0.16,0,8,4,1 fi=-1 bump=2 chrome=1 rl=0.70,0.60,0.22,0.12,0,8,5"},   // '80 Impaler
    {0xd7278283u, "classic L=5.60 W=2.00 H=1.44 nose=0.08 tail=0.06 noseTop=0.08 fl=0.70,0.66,0.16,0.11,0,8,6 fg=0.62,0.36,0.24,0,8,3,1 fi=-1 bump=2 chrome=1 roof=1 rl=0.76,0.60,0.18,0.14,0,8,5"},   // '85 Emperor
    {0xdcbe2e3fu, "wagon L=5.30 W=1.92 H=1.44 face=1 fl=0.70,0.66,0.16,0.11,0,8,6 fg=0.62,0.50,0.16,0,8,4,1 fi=-1 bump=2 chrome=1 stripe=1 rl=0.80,0.60,0.12,0.16,0,8,1"},   // '85 Woodland
    {0x7eaac5f4u, "sedan L=4.80 W=1.78 H=1.40 nose=0.16 noseTop=0.14 fl=0.64,0.68,0.26,0.08,0.02,8,4 drl=0 fg=0.56,0.40,0.05,0,8,2,0 fi=-1 bump=1 rl=0.66,0.66,0.24,0.10,0,8,5"},   // '92 Grouse
    {0xe3788bb1u, "sedan L=5.10 W=1.90 H=1.42 nose=0.18 noseTop=0.16 bowF=0.4 fl=0.66,0.68,0.24,0.08,0.03,4,0 drl=0 fg=0.50,0.40,0.06,0,8,2,0 fi=0.20,0.60,0.06,0 rl=0.5,0.66,0.5,0.08,0,4,4"},   // '95 Impaler SZ
    {0x3a196ceau, "sedan L=4.80 W=1.78 H=1.42 nose=0.18 noseTop=0.14 bowF=0.4 fl=0.64,0.68,0.26,0.08,0.03,4,0 drl=0 fg=0.52,0.30,0.08,0,8,1,1 fi=0.20,0.60,0.06,0 rl=0.68,0.68,0.22,0.10,0.01,4,0"},   // '98 Feroci
    {0xb98738f8u, "liftback L=5.00 W=1.92 H=1.40 fl=0.66,0.72,0.26,0.07,0.04,4,0 drl=2 fg=0.42,0.40,0.30,-0.12,6,4,1 fi=0.12,0.66,0.05,0 fc=0.78,0.22,0.12,0.09,0 rl=0.5,0.74,0.5,0.05,0,4,4"},   // Animus
    {0xd3d366b1u, "sedan L=4.85 W=1.82 H=1.46 fl=0.64,0.72,0.28,0.09,0.04,4,0 drl=0 fg=0.50,0.36,0.10,0,8,1,1 fi=0.18,0.60,0.08,0 rl=0.68,0.70,0.24,0.09,0.01,4,0"},   // Asterope GZ
    {0xff2cd77bu, "sedan L=5.00 W=1.86 H=1.46 fl=0.66,0.70,0.28,0.10,0.03,4,0 drl=0 fg=0.56,0.40,0.10,0,8,1,1 fi=0.18,0.60,0.10,0 rl=0.68,0.70,0.22,0.10,0.01,4,0"},   // Bogan
    {0x16186345u, "liftback L=5.00 W=1.88 H=1.44 fl=0.66,0.72,0.26,0.06,0.04,4,3 drl=1 fg=0.48,0.44,0.16,-0.1,8,1,1 fi=0.16,0.66,0.08,0 rl=0.5,0.72,0.5,0.06,0,4,4"},   // Chavos XS
    {0xedb3aebdu, "sedan L=4.70 W=1.80 H=1.46 fl=0.66,0.72,0.26,0.08,0.02,4,4 drl=0 fg=0.56,0.46,0.10,0,8,2,0 fi=0.16,0.66,0.10,0 rl=0.68,0.72,0.22,0.10,0.01,4,0"},   // Greta
    {0x34dd8aa1u, "sedan L=5.00 W=1.84 H=1.48 fl=0.66,0.70,0.26,0.10,0.02,4,0 drl=0 fg=0.56,0.36,0.14,0,8,1,1 fi=0.18,0.60,0.08,0 chrome=1 rl=0.68,0.70,0.22,0.10,0.01,4,0"},   // Intruder
    {0xf38c4245u, "sedan L=4.90 W=1.88 H=1.44 fl=0.66,0.72,0.28,0.07,0.04,4,0 drl=1 fg=0.46,0.40,0.24,-0.1,6,4,1 fi=-1 fc=0.78,0.24,0.12,0.10,0 rl=0.70,0.72,0.24,0.08,0.01,4,0"},   // Jugular
    {0x57a536c6u, "sedan L=5.10 W=1.94 H=1.52 belt=1.02 hood=0.88 fl=0.66,0.72,0.26,0.08,0.03,4,0 drl=1 fg=0.50,0.40,0.12,0,8,2,1 fi=0.18,0.66,0.10,0 rl=0.70,0.72,0.24,0.08,0.01,4,0"},   // Lowline
    {0x20fe4623u, "sedan L=5.10 W=1.92 H=1.50 belt=1.02 hood=0.88 nose=0.14 fl=0.66,0.70,0.22,0.08,0.02,4,0 drl=0 fg=0.50,0.42,0.28,0,8,5,1 fi=0.16,0.60,0.06,0 rl=0.70,0.70,0.22,0.10,0,4,0"},   // PMP 700
    {0xbb6b404fu, "sedan L=5.00 W=1.86 H=1.44 nose=0.12 noseTop=0.12 fl=0.66,0.66,0.26,0.08,0,8,4 drl=0 fg=0.56,0.40,0.08,0,8,2,1 fi=-1 rl=0.70,0.66,0.22,0.12,0,8,5"},   // Primo
    {0xa4d99b7du, "liftback L=4.98 W=1.96 H=1.44 fl=0.66,0.72,0.26,0.06,0.04,4,3 drl=1 fg=0,0 fi=0.16,0.56,0.08,0 rl=0.70,0.72,0.24,0.07,0.01,4,0"},   // Raiden
    {0xcff986ebu, "sedan L=5.00 W=1.90 H=1.44 fl=0.66,0.72,0.28,0.08,0.04,4,0 drl=1 fg=0.46,0.38,0.22,0,8,1,3 fi=0.16,0.66,0.08,0 fc=0.76,0.22,0.14,0.10,0 rl=0.70,0.72,0.24,0.08,0.01,4,0"},   // Schafter S
    {0x33f2dea5u, "sedan L=5.40 W=1.96 H=1.46 belt=0.96 hood=0.82 nose=0.14 tail=0.12 noseTop=0.12 ua=0.34 ub=0.45 uc=0.68 ud=0.79 fl=0.66,0.66,0.22,0.09,0,8,4 drl=0 fg=0.58,0.34,0.14,0,8,3,1 fi=-1 chrome=1 stripe=1 rl=0.72,0.62,0.18,0.15,0,8,5 rbar=0"},   // Stanier G2
    {0x3adb9758u, "hatch L=4.50 W=1.86 H=1.44 flare=0.03 fl=0.64,0.70,0.28,0.06,0.04,4,3 drl=1 fg=0.42,0.40,0.18,-0.2,6,4,2 fi=-1 fc=0.76,0.22,0.14,0.12,0 rl=0.70,0.74,0.24,0.06,0.02,4,0"},   // Sugoi
    {0xb5d306a4u, "sedan L=4.90 W=1.86 H=1.44 fl=0.66,0.72,0.26,0.08,0.03,4,0 drl=2 fg=0.42,0.40,0.32,-0.12,6,4,1 fi=0.12,0.66,0.05,0 rl=0.68,0.72,0.24,0.08,0.01,4,0"},   // Tailgater S
    {0x737daec2u, "liftback L=4.90 W=1.88 H=1.42 fl=0.66,0.72,0.28,0.07,0.04,4,0 drl=1 fg=0.48,0.44,0.12,0,8,4,1 fi=0.16,0.66,0.08,0 rl=0.5,0.74,0.5,0.06,0,4,4"},   // Transient
    {0x56cdee7du, "sedan L=5.00 W=1.90 H=1.44 fl=0.66,0.72,0.28,0.07,0.04,4,0 drl=1 fg=0.46,0.56,0.18,-0.1,8,2,1 fi=0.16,0.66,0.08,0 rl=0.70,0.72,0.24,0.08,0.01,4,0"},   // V-STR
    {0x63171d46u, "roadster L=4.10 W=1.82 H=1.22 R=0.35 flare=0.07 nose=0.22 noseTop=0.18 bowF=0.7 fl=0.72,0.66,0.12,0.10,0,2,1 drl=0 fg=0.40,0.34,0.16,0,2,0,1 fi=-1 rl=0.72,0.62,0.08,0.08,0,2,2 rbar=0"},   // '64 Mamba GT
    {0xfc878c91u, "coupe L=4.60 W=1.74 H=1.36 conv=1 nose=0.10 noseTop=0.10 fl=0.64,0.66,0.20,0.10,0,8,6 drl=0 fg=0.62,0.10,0.14,0,8,3,1 twin=1 fi=-1 bump=1 rl=0.70,0.64,0.24,0.14,0,8,5 rbar=0"},   // '85 Sentinel
    {0xc189e231u, "sports L=4.30 W=1.78 H=1.30 R=0.33 ua=0.36 ub=0.48 uc=0.60 ud=0.97 nose=0.22 noseTop=0.2 bowF=0.6 hood=0.66 fl=0.70,0.74,0.12,0.12,0,2,1 drl=0 fg=0,0 fi=0.22,0.50,0.06,0 bump=1 rl=0.5,0.62,0.5,0.06,0,4,4 rbar=0"},   // '88 Comet
    {0xc1e908d2u, "roadster L=4.45 W=1.92 H=1.20 R=0.35 flare=0.06 hood=0.70 af=0.22 ua=0.46 ub=0.56 uc=0.66 ud=0.82 nose=0.22 noseTop=0.18 bowF=0.7 fl=0.62,0.70,0.24,0.08,0.03,4,0 drl=0 fg=0.32,0.40,0.08,0,4,0,0 fi=-1 rl=0.68,0.70,0.16,0.10,0,2,2 stripe=0"},   // Banshee
    {0x7b8ab45fu, "roadster L=4.60 W=1.96 H=1.24 flare=0.04 hood=0.72 nose=0.20 noseTop=0.16 bowF=0.5 fl=0.64,0.74,0.26,0.06,0.04,4,3 drl=1 fg=0.26,0.44,0.08,0,4,0,0 fi=-1 fc=0.76,0.24,0.14,0.10,0 rl=0.66,0.72,0.20,0.08,0.02,4,0"},   // Carbonizzare
    {0x440851d8u, "roadster soft L=4.50 W=1.86 H=1.28 R=0.34 hood=0.70 af=0.17 ar=0.74 ua=0.38 ub=0.48 uc=0.62 ud=0.96 nose=0.22 noseTop=0.2 bowF=0.7 bowR=0.6 fl=0.66,0.84,0.15,0.15,0,2,1 drl=0 fg=0,0 fi=0.20,0.60,0.08,0 fc=0.74,0.24,0.14,0.10,0 rl=0.5,0.70,0.5,0.05,0,4,4 rbar=0"},   // Comet S2
    {0x067bc037u, "sports L=4.50 W=1.94 H=1.22 flare=0.04 hood=0.70 scoop=2 nose=0.20 noseTop=0.16 bowF=0.4 fl=0.64,0.74,0.26,0.06,0.05,4,3 drl=1 fg=0.26,0.56,0.11,0,4,0,0 fi=-1 fc=0.78,0.24,0.10,0.10,0 rl=0.62,0.74,0.26,0.06,0.02,4,0 rbar=0 ex=11"},   // Coquette
    {0x98f65a5eu, "super L=4.62 W=2.02 H=1.18 fl=0.66,0.76,0.24,0.06,0.04,4,3 drl=1 fg=0.24,0.36,0.10,0,4,0,0 fc=0.76,0.30,0.22,0.16,0 rl=0.66,0.74,0.24,0.05,0.02,4,4"},   // Coquette D10
    {0x4dc079d7u, "sports L=4.40 W=1.86 H=1.26 ua=0.38 ub=0.50 uc=0.62 ud=0.93 nose=0.20 noseTop=0.18 bowF=0.6 fl=0.66,0.74,0.16,0.09,0.02,2,0 drl=1 fg=0.22,0.40,0.10,0,4,0,0 fi=-1 fc=0.76,0.26,0.14,0.12,0 rl=0.5,0.74,0.5,0.05,0,4,4"},   // Growler
    {0x070da056u, "roadster L=4.30 W=1.80 H=1.20 conv=0 R=0.34 ua=0.42 ub=0.54 uc=0.66 ud=0.90 nose=0.22 noseTop=0.2 bowF=0.8 hood=0.68 flare=0.06 fl=0.66,0.66,0.12,0.12,0,2,1 drl=0 fg=0.32,0.44,0.08,0,4,0,1 fi=-1 rl=0.66,0.66,0.10,0.08,0,2,2 rbar=0"},   // Kit Car
    {0x91ca96eeu, "sports L=4.60 W=1.92 H=1.28 fl=0.66,0.74,0.26,0.05,0.04,4,3 drl=1 fg=0.22,0.40,0.08,0,4,0,0 fi=-1 fc=0.76,0.26,0.14,0.12,0 rl=0.5,0.74,0.5,0.05,0,4,4"},   // Neon
    {0xa774b5a6u, "sedan L=5.10 W=1.90 H=1.44 fl=0.66,0.72,0.28,0.08,0.04,4,0 drl=1 fg=0.46,0.40,0.22,0,8,1,1 fi=0.16,0.66,0.08,0 rl=0.70,0.72,0.24,0.08,0.01,4,0"},   // Schafter V12
    {0x39da2754u, "sedan L=4.50 W=1.74 H=1.42 R=0.34 nose=0.16 noseTop=0.14 fl=0.64,0.70,0.26,0.09,0.03,4,0 drl=0 fg=0.52,0.30,0.08,0,8,2,3 fi=0.20,0.70,0.12,0 rl=0.70,0.70,0.24,0.11,0.01,4,0 rbar=0"},   // Sultan
    {0x0d4e5f4du, "super L=4.50 W=1.98 H=1.14 nose=0.18 noseTop=0.2 hood=0.62 fl=0.66,0.74,0.24,0.05,0,4,5 drl=0 fg=0.22,0.56,0.06,0,8,2,0 fi=-1 fc=-1 rl=0.5,0.62,0.5,0.10,0,8,0 rbar=0"},   // '95 Cheetah
    {0xac33179cu, "super L=4.50 W=2.00 H=1.12 nose=0.20 noseTop=0.2 fl=0.66,0.74,0.24,0.05,0,4,5 drl=0 fg=0.24,0.50,0.08,0,8,2,0 fi=-1 fc=0.76,0.24,0.14,0.08,0 rl=0.66,0.64,0.10,0.08,0,2,2 rbar=0"},   // '96 Infernus
    {0x4ee74355u, "super L=4.70 W=2.06 H=1.12 fl=0.66,0.76,0.22,0.05,0.03,4,3 drl=1 fg=0.22,0.30,0.12,0,4,0,0 fc=0.70,0.32,0.26,0.18,0 rl=0.5,0.72,0.5,0.04,0,4,4"},   // Emerus
    {0x3944d5a0u, "super L=4.65 W=2.02 H=1.14 fl=0.66,0.76,0.24,0.05,0.04,4,3 drl=1 fg=0.22,0.40,0.10,0,4,0,0 fc=0.74,0.30,0.22,0.16,0 rl=0.66,0.74,0.24,0.05,0.02,4,4"},   // Furia
    {0xbb78956au, "super L=4.70 W=2.04 H=1.16 fl=0.66,0.76,0.24,0.05,0.04,4,3 drl=1 fg=0.22,0.40,0.10,0,4,0,0 fc=0.74,0.30,0.22,0.14,0 rl=0.66,0.72,0.16,0.08,0,2,2"},   // Itali RSX
    {0x1044926fu, "super L=4.50 W=2.00 H=1.14 fl=0.66,0.76,0.24,0.05,0.04,4,3 drl=1 fc=0.72,0.30,0.24,0.16,0 rl=0.66,0.74,0.24,0.05,0.02,4,4"},   // Tempesta
    {0x3e3d1f59u, "super L=4.80 W=2.06 H=1.12 fl=0.66,0.76,0.22,0.05,0.03,4,3 drl=1 fc=0.72,0.30,0.24,0.16,0 rl=0.5,0.72,0.5,0.04,0,4,4"},   // Thrax
    {0x78529595u, "super L=4.60 W=2.04 H=1.12 fl=0.62,0.82,0.24,0.05,0.05,4,3 drl=1 fc=0.72,0.30,0.24,0.16,0 rl=0.66,0.72,0.24,0.05,0.02,4,4"},   // Vitello
    {0xd757d97du, "super L=4.70 W=2.04 H=1.14 fl=0.66,0.76,0.24,0.05,0.04,4,3 drl=1 fg=0.22,0.50,0.10,0,4,0,0 fc=0.74,0.30,0.22,0.14,0 rl=0.5,0.72,0.5,0.05,0,4,4"},   // Zorrusso
    {0x4c80eb0eu, "bus L=10.5 fl=0.78,0.30,0.12,0.06,0,8,4 fg=0,0 fi=-1"},   // Airport Bus
    {0xf57463bbu, "bus L=12.0 fl=0.78,0.30,0.12,0.06,0,8,4 fg=0,0 fi=-1"},   // Bus
    {0x84718d34u, "bus L=12.5 H=3.40 ride=0.50 belt=1.70 glass=0.04,0.96 pillars=8 fl=0.76,0.28,0.14,0.05,0,8,4 fg=0.24,0.50,0.06,0,8,1,0 fi=-1"},   // Dashound
    {0xbe819c63u, "boxtruck L=7.00 W=2.30 H=2.80 ride=0.40 R=0.40 belt=1.28 hood=1.15 ua=0.12 ub=0.20 uc=0.30 ud=0.31 nose=0.14 noseTop=0.14 fl=0.76,0.66,0.16,0.10,0,8,4 fg=0.60,0.44,0.18,0,8,1,1 bump=1 box=0.32,2.90,1"},   // Rental Bus
    {0x9a0dc77fu, "-"},   // Seacab
    {0x0a90ed5cu, "semi fl=0.86,0.46,0.08,0.06,0,2,1 fg=0.50,0.60,0.44,0,8,5,1 bump=2 chrome=1"},   // '81 Phantom Custom
    {0x7a61b330u, "semi ride=0.75 belt=1.60 hood=1.55 L=7.80 H=2.80 ub=0.26 uc=0.38 ud=0.40 fl=0.80,0.60,0.12,0.08,0,8,4 fg=0.56,0.56,0.34,0,8,4,1 bump=1"},   // '97 Benson
    {0x32b91ae8u, "semi L=8.40 H=3.00 ub=0.30 uc=0.42 ud=0.44 box=0.45,2.90,0 fl=0.80,0.58,0.12,0.08,0,8,4 fg=0.56,0.58,0.40,0,8,4,1 bump=2 chrome=1"},   // Biff
    {0x70cb15b3u, "pickup L=7.00 W=2.40 H=2.50 R=0.50 ride=0.56 belt=1.50 hood=1.46 ub=0.28 uc=0.46 ud=0.48 fl=0.76,0.62,0.16,0.182,0,8,4 fg=0.58,0.63,0.42,0,8,4,1 bump=2 chrome=1"},   // Guardian TX2
    {0x5a82f9aeu, "semi L=6.40 H=3.60 ub=0.10 uc=0.40 ud=0.42 hood=2.05 belt=2.05 ua=0.03 ub=0.08 uc=0.30 ud=0.32 fl=0.82,0.34,0.10,0.05,0,8,4 fg=0.40,0.50,0.24,0,8,4,1 bump=2 chrome=1"},   // Hauler
    {0x2954a08au, "boxtruck L=7.40 W=2.30 H=2.50 ride=0.62 hood=1.60 belt=1.62 ua=0.02 ub=0.07 uc=0.24 ud=0.26 nose=0.08 noseTop=0.10 fl=0.80,0.40,0.14,0.07,0,8,4 fg=0.40,0.50,0.10,0,8,2,1 bump=1 box=0.27,3.50,0"},   // Iota
    {0x9c46d824u, "semi ride=0.75 belt=1.60 hood=1.55 L=8.60 H=3.00 ub=0.26 uc=0.36 ud=0.38 box=0.40,3.30,1 fl=0.80,0.60,0.12,0.08,0,8,4 fg=0.56,0.56,0.34,0,8,2,1 bump=1"},   // MB2-10
    {0x35ed670bu, "boxtruck L=7.20 W=2.30 H=2.50 ride=0.62 hood=1.60 belt=1.62 ua=0.02 ub=0.07 uc=0.24 ud=0.26 nose=0.08 noseTop=0.10 fl=0.80,0.40,0.14,0.07,0,8,4 fg=0.40,0.50,0.10,0,8,2,2 bump=1 box=0.27,3.40,0"},   // Mule
    {0x21eee87du, "semi L=7.00 fl=0.84,0.50,0.10,0.07,0,8,4 fg=0.50,0.58,0.42,0,8,5,1 bump=2 chrome=1"},   // Packer
    {0x9a5b1dccu, "semi L=8.40 fl=0.86,0.46,0.08,0.06,0,2,1 fg=0.50,0.60,0.44,0,8,5,1 bump=2 chrome=1"},   // Rubble
    {0x02e19879u, "semi L=8.20 ub=0.30 uc=0.42 ud=0.44 box=0.45,2.90,1 fl=0.80,0.58,0.12,0.08,0,8,4 fg=0.56,0.58,0.40,0,8,4,1 bump=2"},   // Tipper
    {0xac0ebe9cu, "bus L=12.0 fl=0.78,0.30,0.12,0.06,0,8,4 fg=0,0 fi=-1"},   // Bus
    {0x8682a85cu, "-"},   // Spreader
    {0x443aefb6u, "-"},   // Voyager
    {0xb9c8d333u, "-"},   // Wheelchair
    {0xd7855a4du, "bus L=12.0 fl=0.78,0.30,0.12,0.06,0,8,4 fg=0,0 fi=-1"},   // bus2_dmg
    {0x77f52591u, "-"},   // '32 Golfer
    {0xb12314e0u, "semi ride=0.80 belt=1.65 hood=1.60 L=7.40 H=2.80 ub=0.30 uc=0.42 ud=0.44 fl=0.80,0.60,0.12,0.10,0,2,1 fg=0.56,0.56,0.34,0,8,2,1 bump=2"},   // '80 Yankee
    {0xdff0594cu, "-"},   // '82 Caddy
    {0x5d0aac8fu, "-"},   // Airtug
    {0x44623884u, "-"},   // Caddy
    {0x58e49664u, "-"},   // Lifta
    {0xcd935ef9u, "-"},   // Ripley
    {0x5dbbf4bau, "-"},   // Telehandler
    {0x744ca80du, "boxtruck L=6.60 W=2.30 H=2.80 ride=0.40 R=0.40 belt=1.28 hood=1.15 ua=0.12 ub=0.20 uc=0.30 ud=0.31 nose=0.14 noseTop=0.14 fl=0.76,0.66,0.14,0.10,0,8,4 fg=0.60,0.44,0.18,0,8,1,1 bump=2 chrome=1 box=0.30,2.80,1"},   // Taco Van
    {0x3d29cd2bu, "van L=4.70 W=1.98 H=2.00 R=0.36 hood=0.92 ua=0.09 ub=0.20 nose=0.12 noseTop=0.2 fl=0.74,0.58,0.10,0.10,0,2,1 fg=0.58,0.54,0.12,0,8,1,1 bump=2 chrome=1"},   // '74 Youga
    {0xf8d48e7au, "boxtruck L=7.40 W=2.40 H=3.00 ride=0.40 R=0.40 belt=1.28 hood=1.15 ua=0.12 ub=0.20 uc=0.30 ud=0.31 nose=0.14 noseTop=0.14 fl=0.78,0.60,0.14,0.08,0,8,4 fg=0.58,0.56,0.22,0,8,2,1 bump=2 chrome=1 box=0.22,3.00,1"},   // '78 Journey
    {0x1779bdf3u, "van L=5.40 W=2.02 H=2.08 fl=0.76,0.62,0.14,0.10,0,8,4 fg=0.60,0.50,0.18,0,8,4,1 bump=2 chrome=1"},   // '79 Youga XL
    {0x3e5dc117u, "boxtruck L=7.60 W=2.40 H=3.10 ride=0.40 R=0.40 belt=1.28 hood=1.15 ua=0.12 ub=0.20 uc=0.30 ud=0.31 nose=0.14 noseTop=0.14 fl=0.78,0.60,0.14,0.08,0,8,4 fg=0.58,0.56,0.20,0,8,2,1 bump=2 chrome=1 box=0.22,3.10,1 stripe=1"},   // '83 Moocher
    {0x11598105u, "boxtruck L=8.00 W=2.45 H=3.20 ride=0.40 R=0.40 belt=1.28 hood=1.15 ua=0.12 ub=0.20 uc=0.30 ud=0.31 nose=0.14 noseTop=0.14 fl=0.78,0.60,0.14,0.08,0,8,4 fg=0.58,0.56,0.20,0,8,2,1 bump=1 box=0.20,3.20,1"},   // '95 Trotter
    {0xafbb2ca4u, "van L=5.40 W=2.02 H=2.10 fl=0.74,0.64,0.16,0.10,0,8,4 fg=0.60,0.46,0.18,0,8,2,1 bump=1"},   // '98 Burrito
    {0x898ecceau, "boxtruck L=6.60 W=2.40 H=2.90 ride=0.45 R=0.42 hood=1.15 belt=1.25 ua=0.06 ub=0.12 uc=0.30 ud=0.31 nose=0.10 noseTop=0.10 fl=0.76,0.62,0.12,0.10,0,2,1 fg=0.60,0.44,0.14,0,8,2,1 bump=2 box=0.26,2.90,1"},   // Boxville
    {0x4543b74du, "van L=5.60 W=2.02 H=2.10 fl=0.74,0.64,0.18,0.10,0.02,8,4 fg=0.60,0.50,0.22,0,8,4,1 bump=1 chrome=1"},   // Rumpo
    {0xae679517u, "van L=5.60 W=2.04 H=2.40 face=0 ub=0.26 fl=0.70,0.68,0.22,0.07,0.03,4,0 drl=1 fg=0.50,0.40,0.14,-0.1,8,2,2 fi=0.18,0.60,0.08,0 bump=1"},   // Shifter
    {0x875550ceu, "van L=5.00 W=2.02 H=1.98 face=0 ub=0.26 fl=0.70,0.68,0.22,0.07,0.03,4,0 drl=1 fg=0.50,0.40,0.14,-0.1,8,2,2 fi=0.18,0.60,0.08,0 bump=1 glass=0.26,0.96 pillars=3"},   // Shuttle
    {0xed7eada4u, "cuv L=5.15 W=2.00 H=1.72 nose=0.18 fl=0.66,0.70,0.24,0.08,0.02,4,0 drl=0 fg=0.50,0.40,0.14,0,8,1,1 fi=0.16,0.60,0.08,0 clad=0"},   // Sojourn
    {0xcfb3870cu, "van L=5.40 W=2.02 H=2.10 fl=0.76,0.62,0.14,0.12,0,8,4 fg=0.60,0.46,0.20,0,8,4,1 bump=2 chrome=1"},   // Speedo
    {0x5f1cde43u, "van L=6.20 W=2.04 H=2.60 face=0 ub=0.24 fl=0.70,0.68,0.22,0.07,0.03,4,0 drl=1 fg=0.50,0.40,0.14,-0.1,8,2,2 fi=0.18,0.60,0.08,0 bump=1 glass=0.24,0.96 pillars=4"},   // Spritz
    {0xae2cc02au, "cuv L=5.20 W=2.00 H=1.76 fl=0.66,0.72,0.26,0.06,0.04,4,3 drl=1 fg=0.36,0.56,0.16,-0.1,6,2,0 fi=-1 rl=0.70,0.72,0.24,0.08,0,4,0 clad=0"},   // Vivanite
    {0x44546439u, "roadster L=3.70 W=1.72 H=1.32 R=0.38 rimk=0.55 ride=0.36 belt=0.92 hood=0.86 deck=0.90 flare=0.08 ua=0.40 ub=0.50 nose=0.30 noseTop=0.3 bowF=0.9 fl=0.70,0.62,0.12,0.12,0,2,1 drl=0 fg=0,0 fi=-1 rl=0.70,0.60,0.08,0.08,0,2,3 rbar=0"},   // '73 Injection
    {0x0b6cd7a4u, "roadster L=3.80 W=1.80 H=1.40 R=0.42 rimk=0.50 ride=0.42 belt=0.98 hood=0.92 deck=0.96 flare=0.08 ua=0.40 ub=0.50 nose=0.20 noseTop=0.2 bowF=0.6 fl=0.70,0.62,0.12,0.12,0,2,1 drl=0 fg=0,0 fi=-1 rl=0.70,0.60,0.08,0.08,0,2,3 rbar=0"},   // '77 Bandito
};
