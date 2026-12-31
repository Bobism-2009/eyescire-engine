/* The ready-made effects (included in fx.inl). The text is what an object's
   fx holds; see fx.inl. group: where the Create menu draws a line. */

struct FxPreset { const char* name; int group; const char* text; };

static const FxPreset kFxPresets[] = {
    /* ---- fire and smoke ---- */
    { "Campfire", 0,
      "name=Flames;shape=flame;add=62;bright=115;rate=46;life=850;lifevar=35;from=disc;sx=12;sy=2;sz=12;speed=48;speedvar=45;spread=10;"
      "stir=16;stirsize=45;size=40;turn=0;color=0:ffb14a,0.3:ff7a1c,0.7:c8320a,1:3a0c03;fade=0:0,0.12:90,0.55:70,1:0;grow=0:55,0.25:100,1:35"
      "~name=Glow;shape=glow;add=100;bright=45;rate=8;life=700;from=point;oy=-14;speed=6;size=92;turn=0;color=0:ff7a1e;fade=0:0,0.3:55,1:0"
      "~name=Smoke;shape=smoke;lit=100;rate=9;life=4200;from=disc;sx=8;sy=2;sz=8;oy=-40;speed=52;spread=10;drag=35;wind=60;grav=-14;stir=12;stirsize=90;"
      "size=46;spin=25;color=0:5c544e,0.4:7a7570,1:94908c;fade=0:0,0.18:34,0.6:18,1:0;grow=0:45,1:260"
      "~name=Embers;shape=dot;add=100;bright=900;rate=13;life=2300;lifevar=50;from=disc;sx=10;sy=2;sz=10;speed=75;speedvar=60;spread=22;drag=40;wind=80;"
      "stir=46;stirsize=50;size=2;color=0:ffc060,0.6:ff6a18,1:b02000;fade=0:100,0.7:80,1:0;flicker=50"
      "~name=Light;shape=light;bright=230;range=360;flicker=45;oy=-24;color=0:ff8a35" },
    { "Torch", 0,
      "name=Flame;shape=flame;add=66;bright=130;rate=42;life=520;lifevar=35;from=disc;sx=4;sy=1;sz=4;speed=44;speedvar=40;spread=7;stir=10;stirsize=30;"
      "size=21;turn=0;color=0:ffc062,0.35:ff8420,0.75:d23c0a,1:3a0c03;fade=0:0,0.12:90,0.55:70,1:0;grow=0:60,0.25:100,1:30"
      "~name=Glow;shape=glow;add=100;bright=45;rate=9;life=600;oy=-8;speed=4;size=54;turn=0;color=0:ff8426;fade=0:0,0.3:50,1:0"
      "~name=Smoke;shape=smoke;lit=100;rate=7;life=1900;oy=-24;speed=40;spread=9;drag=30;wind=60;stir=8;size=16;spin=30;"
      "color=0:3a332e,1:6e6a66;fade=0:0,0.2:24,1:0;grow=0:50,1:240"
      "~name=Sparks;shape=dot;add=100;bright=800;rate=5;life=1100;lifevar=50;speed=62;speedvar=60;spread=24;stir=30;stirsize=40;size=1;"
      "color=0:ffc060,1:c02800;fade=0:100,1:0"
      "~name=Light;shape=light;bright=170;range=280;flicker=45;oy=-10;color=0:ff8f3c" },
    { "Big Fire", 0,
      "name=Flames;shape=flame;add=55;bright=80;rate=95;life=1250;lifevar=40;from=disc;sx=46;sy=3;sz=46;speed=96;speedvar=50;spread=9;stir=34;stirsize=90;"
      "size=104;turn=0;color=0:ffb14a,0.3:ff7a1c,0.7:c8320a,1:3a0c03;fade=0:0,0.1:85,0.55:66,1:0;grow=0:50,0.3:100,1:40"
      "~name=Glow;shape=glow;add=100;bright=35;rate=9;life=900;oy=-40;speed=10;size=250;turn=0;color=0:ff6e18;fade=0:0,0.3:50,1:0"
      "~name=Smoke;shape=smoke;lit=100;rate=17;life=6500;from=disc;sx=36;sy=4;sz=36;oy=-110;speed=95;spread=10;drag=30;wind=70;grav=-22;stir=26;stirsize=160;"
      "size=120;spin=18;color=0:3c3632,0.35:56514d,1:86827e;fade=0:0,0.15:48,0.6:26,1:0;grow=0:45,1:300"
      "~name=Embers;shape=dot;add=100;bright=600;rate=70;life=3000;lifevar=50;from=disc;sx=42;sy=3;sz=42;speed=150;speedvar=60;spread=20;drag=40;wind=90;"
      "stir=90;stirsize=90;size=3;color=0:ffc060,0.6:ff6a18,1:b02000;fade=0:100,0.7:80,1:0;flicker=50"
      "~name=Light;shape=light;bright=300;range=760;flicker=40;oy=-60;color=0:ff8030" },
    { "Chimney Smoke", 0,
      "name=Smoke;shape=smoke;lit=100;rate=13;life=8000;lifevar=25;warm=1;from=disc;sx=9;sy=1;sz=9;speed=46;speedvar=20;spread=5;drag=22;wind=90;grav=-9;"
      "stir=13;stirsize=130;size=30;sizevar=25;spin=16;color=0:c2c0be,1:e6e5e4;fade=0:0,0.06:55,0.5:28,1:0;grow=0:60,0.3:180,1:520" },
    { "Steam", 0,
      "name=Steam;shape=smoke;lit=85;rate=34;life=1700;lifevar=30;from=disc;sx=5;sy=1;sz=5;speed=120;speedvar=25;spread=9;drag=130;wind=70;grav=-34;"
      "stir=20;stirsize=60;size=15;spin=40;color=0:ffffff,1:e6ecf0;fade=0:0,0.1:46,0.45:22,1:0;grow=0:50,0.4:210,1:470" },

    /* ---- sparks and explosions ---- */
    { "Welding Sparks", 1,
      "name=Sparks;shape=spark;add=100;bright=700;rate=190;life=900;lifevar=60;speed=260;speedvar=70;spread=58;grav=520;drag=25;hit=bounce;bounce=45;"
      "size=3;stretch=24;turn=0;color=0:fff2d0,0.4:ffb64c,1:ff4a08;fade=0:100,0.7:85,1:0"
      "~name=Flash;shape=glow;add=100;bright=420;rate=26;life=70;speed=0;size=46;sizevar=70;turn=0;color=0:a8cfff;fade=0:80,1:0"
      "~name=Smoke;shape=smoke;lit=100;rate=9;life=1800;speed=32;spread=20;wind=60;drag=40;size=18;spin=30;color=0:9a9c9e;fade=0:0,0.2:18,1:0;grow=0:50,1:260"
      "~name=Light;shape=light;bright=200;range=320;flicker=95;color=0:9fc8ff" },
    { "Explosion", 1,
      "name=Flash;shape=glow;add=100;bright=450;burst=1;count=2;life=130;lifevar=0;speed=0;size=420;sizevar=10;turn=0;color=0:fff1c8,1:ff9a3c;fade=0:100,1:0;grow=0:55,1:100"
      "~name=Fireball;shape=smoke;add=62;bright=230;burst=1;count=54;life=780;lifevar=40;from=ball;sx=16;sy=16;sz=16;dir=out;speed=330;speedvar=55;drag=420;grav=-50;"
      "size=88;spin=70;color=0:ffd27a,0.22:ff8a24,0.55:c8380a,1:2a130c;fade=0:100,0.5:80,1:0;grow=0:35,0.35:100,1:135"
      "~name=Smoke;shape=smoke;lit=100;burst=1;count=46;over=160;delay=90;life=3400;lifevar=35;from=ball;sx=34;sy=26;sz=34;dir=out;speed=190;speedvar=50;drag=280;grav=-26;wind=60;"
      "stir=16;stirsize=110;size=96;spin=24;color=0:3a3430,0.3:58524e,1:8c8884;fade=0:0,0.08:72,0.5:40,1:0;grow=0:45,0.3:120,1:230"
      "~name=Sparks;shape=spark;add=100;bright=1200;burst=1;count=170;life=1300;lifevar=60;dir=any;speed=620;speedvar=70;grav=560;drag=70;hit=bounce;bounce=35;"
      "size=4;stretch=22;turn=0;color=0:fff0c4,0.35:ffae44,1:ff3c04;fade=0:100,0.7:85,1:0"
      "~name=Bits;shape=paper;lit=100;burst=1;count=36;life=2600;lifevar=40;dir=any;speed=430;speedvar=60;grav=640;drag=20;hit=bounce;bounce=30;"
      "size=8;sizevar=70;spin=720;color=0:231f1c;fade=0:100,0.85:100,1:0"
      "~name=Shockwave;shape=ring;add=70;bright=130;burst=1;count=1;life=420;lifevar=0;speed=0;face=ground;size=620;sizevar=0;turn=0;color=0:ffe6c4;fade=0:55,1:0;grow=0:8,0.4:68,1:100"
      "~name=Dust;shape=smoke;lit=100;burst=1;count=40;life=1900;lifevar=35;from=ring;sx=30;sy=3;sz=30;dir=out;speed=330;speedvar=40;drag=330;size=56;spin=30;"
      "color=0:8d8272;fade=0:0,0.1:34,1:0;grow=0:45,1:210"
      "~name=Light;shape=light;burst=1;life=480;bright=420;range=1100;color=0:ffc070,1:ff5a14;fade=0:100,1:0" },
    { "Muzzle Flash", 1,
      "name=Flash;shape=star;add=100;bright=900;burst=1;count=2;life=60;lifevar=0;speed=0;size=64;sizevar=30;color=0:fff0c0,1:ffa23c;fade=0:100,1:0"
      "~name=Core;shape=glow;add=100;bright=700;burst=1;count=2;life=70;lifevar=0;speed=0;size=54;turn=0;color=0:ffc266;fade=0:100,1:0"
      "~name=Jet;shape=spark;add=100;bright=900;burst=1;count=14;life=110;lifevar=50;speed=520;speedvar=50;spread=14;size=7;stretch=34;turn=0;color=0:ffe2a0,1:ff6a14;fade=0:100,1:0"
      "~name=Smoke;shape=smoke;lit=100;burst=1;count=6;life=850;speed=80;spread=16;drag=260;wind=60;size=17;spin=50;color=0:b4b2ae;fade=0:0,0.12:30,1:0;grow=0:50,1:270"
      "~name=Light;shape=light;burst=1;life=80;bright=170;range=420;color=0:ffc878;fade=0:100,1:0" },
    { "Fireworks", 1,
      "name=Rocket;shape=dot;add=100;bright=800;burst=1;count=130;over=950;again=2900;life=420;lifevar=50;my=-420;speed=18;spread=180;grav=60;size=5;"
      "color=0:ffe6b0,1:ff7a20;fade=0:80,1:0;grow=0:100,1:30"
      "~name=Burst;shape=dot;add=100;bright=260;burst=1;count=320;delay=950;again=2900;life=1750;lifevar=22;oy=-420;dir=any;speed=360;speedvar=12;drag=210;grav=95;size=8;"
      "hueall=100;hue=4;color=0:ff5050,0.75:ff4040,1:802020;fade=0:100,0.55:95,1:0;grow=0:100,1:45;flicker=20"
      "~name=Trails;shape=spark;add=100;bright=550;burst=1;count=320;delay=950;again=2900;life=1450;lifevar=22;oy=-420;dir=any;speed=340;speedvar=16;drag=210;grav=95;size=4;stretch=95;turn=0;"
      "hueall=100;color=0:ff5050;fade=0:60,1:0"
      "~name=Crackle;shape=star;add=100;bright=1100;burst=1;count=150;delay=1750;over=700;again=2900;life=230;lifevar=60;oy=-420;from=ball;sx=150;sy=140;sz=150;speed=0;size=17;"
      "color=0:fff4d8;fade=0:100,1:0"
      "~name=Flash;shape=glow;add=100;bright=500;burst=1;count=1;delay=950;again=2900;life=200;oy=-420;speed=0;size=380;turn=0;color=0:fff0d8;fade=0:90,1:0" },

    /* ---- magic ---- */
    { "Magic Swirl", 2,
      "name=Motes;color=0:3aa0ff,0.5:7038ff,1:d838ff;shape=dot;add=100;bright=330;rate=95;life=1900;lifevar=25;from=ring;sx=36;sy=2;sz=36;speed=42;speedvar=25;spread=4;swirl=230;size=6;sizevar=60;"
      "color=0:7ac8ff,0.5:9a6cff,1:e86cff;fade=0:0,0.12:100,0.7:85,1:0;grow=0:100,1:35"
      "~name=Mist;shape=smoke;add=90;bright=90;rate=22;life=1700;from=ring;sx=30;sy=2;sz=30;speed=34;spread=6;swirl=190;size=40;spin=40;"
      "color=0:3a78ff,1:a040ff;fade=0:0,0.3:26,1:0;grow=0:60,1:140"
      "~name=Sparkles;shape=star;add=100;bright=900;rate=16;life=600;from=disc;sx=38;sy=30;sz=38;oy=-36;speed=10;size=13;sizevar=60;color=0:e4e8ff;fade=0:0,0.4:100,1:0"
      "~name=Light;shape=light;bright=110;range=280;flicker=15;oy=-30;color=0:8f7cff" },
    { "Healing Aura", 2,
      "name=Ring;shape=ring;add=95;bright=170;rate=1;life=2000;lifevar=0;speed=0;face=ground;oy=-2;size=120;sizevar=0;turn=0;color=0:28ff78;fade=0:0,0.25:70,1:0;grow=0:30,1:100"
      "~name=Motes;color=0:80ffb0,1:18ff68;shape=glow;add=100;bright=230;rate=34;life=1900;lifevar=30;from=ring;sx=48;sy=2;sz=48;speed=44;speedvar=40;spread=3;swirl=35;size=11;sizevar=50;"
      "color=0:c4ffd8,1:3cff8a;fade=0:0,0.2:100,1:0;grow=0:60,0.3:100,1:30"
      "~name=Streaks;shape=spark;add=100;bright=170;rate=15;life=1000;from=disc;sx=42;sy=2;sz=42;speed=86;spread=0;size=5;stretch=330;turn=0;color=0:30ff80;fade=0:0,0.3:55,1:0"
      "~name=Light;shape=light;bright=90;range=260;flicker=10;oy=-20;color=0:62ff9e" },
    { "Portal Ring", 2,
      "name=Edge;shape=glow;add=100;bright=130;rate=240;life=520;lifevar=40;from=ring;sx=56;sy=0;sz=56;dir=out;speed=16;swirl=280;size=13;sizevar=60;color=0:5ab4ff,0.4:1a6cff,1:2a1cff;fade=0:0,0.15:75,1:0"
      "~name=Strands;shape=dot;add=100;bright=380;rate=170;life=1000;lifevar=40;from=ring;sx=60;sy=2;sz=60;dir=in;speed=26;pull=62;swirl=210;size=4;color=0:7ac8ff,1:4a2cff;fade=0:0,0.2:100,1:0"
      "~name=Depth;shape=smoke;add=60;bright=80;rate=20;life=1500;from=disc;sx=40;sy=0;sz=40;speed=2;swirl=120;size=62;spin=60;face=ground;color=0:1a3cff,1:5a1cff;fade=0:0,0.35:42,1:0"
      "~name=Light;shape=light;bright=130;range=340;flicker=12;color=0:5a8cff" },
    { "Pickup Sparkle", 2,
      "name=Burst;color=0:ffdc60,1:ff9a10;shape=star;add=100;bright=420;burst=1;count=20;life=700;lifevar=40;dir=any;speed=150;speedvar=50;drag=320;size=18;sizevar=50;spin=200;"
      "color=0:fff6c0,1:ffc02c;fade=0:100,0.5:90,1:0;grow=0:20,0.2:100,1:20"
      "~name=Motes;color=0:ffc840,1:ff7a08;shape=dot;add=100;bright=420;burst=1;count=44;over=120;life=900;lifevar=40;from=ball;sx=12;sy=12;sz=12;dir=out;speed=95;speedvar=60;drag=170;grav=-70;size=4;"
      "color=0:ffe9a0,1:ff9a1c;fade=0:100,1:0"
      "~name=Ring;shape=ring;add=100;bright=300;burst=1;count=1;life=380;lifevar=0;speed=0;size=110;sizevar=0;turn=0;color=0:ffe69a;fade=0:80,1:0;grow=0:15,0.5:80,1:100"
      "~name=Light;shape=light;burst=1;life=420;bright=60;range=220;color=0:ffd060;fade=0:100,1:0" },

    /* ---- nature and dust ---- */
    { "Dust Puff", 3,
      "name=Dust;shape=smoke;lit=100;burst=1;count=16;life=1000;lifevar=35;from=ring;sx=8;sy=2;sz=8;dir=out;speed=78;speedvar=45;spread=20;drag=360;grav=-12;wind=30;size=30;spin=50;"
      "color=0:a89a84;fade=0:0,0.1:75,1:0;grow=0:45,0.4:120,1:190"
      "~name=Grit;shape=dot;lit=100;burst=1;count=16;life=500;lifevar=40;from=ring;sx=8;sy=1;sz=8;speed=110;speedvar=50;spread=50;grav=520;hit=bounce;bounce=25;size=2;color=0:6e6250;fade=0:100,0.8:100,1:0" },
    { "Falling Leaves", 3,
      "name=Leaves;shape=leaf;lit=100;rate=9;life=9000;lifevar=25;warm=1;from=box;sx=220;sy=20;sz=220;oy=-240;speed=6;spread=180;grav=42;drag=150;wind=85;stir=46;stirsize=110;"
      "hit=stick;size=11;sizevar=40;spin=120;hue=7;color=0:d8781c;fade=0:0,0.04:100,0.88:100,1:0" },
    { "Fireflies", 3,
      "name=Fireflies;size=10;shape=glow;add=100;bright=380;rate=11;life=6000;lifevar=40;warm=1;from=box;sx=200;sy=50;sz=200;oy=-54;speed=4;spread=180;stir=20;stirsize=130;stirspeed=60;"
      "size=8;sizevar=30;flicker=95;color=0:b8ff28;fade=0:0,0.15:100,0.85:100,1:0" },
    { "Floating Dust", 3,
      "name=Dust;shape=dot;lit=70;add=60;bright=120;rate=60;life=9000;lifevar=30;warm=1;from=box;sx=150;sy=90;sz=150;oy=-90;speed=2;spread=180;stir=7;stirsize=150;stirspeed=40;wind=6;drag=20;"
      "size=2;sizevar=60;flicker=45;color=0:fff2dc;fade=0:0,0.2:55,0.8:55,1:0" },
    { "Bubbles", 3,
      "name=Bubbles;shape=bubble;add=45;bright=125;rate=13;life=4200;lifevar=35;from=disc;sx=26;sy=2;sz=26;speed=30;speedvar=40;spread=18;grav=-11;stir=20;stirsize=70;wind=50;drag=30;"
      "size=17;sizevar=70;turn=0;hue=30;color=0:cfeeff;fade=0:0,0.08:85,0.95:85,1:0" },
};
