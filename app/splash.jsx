// Uso: import PeerShareSplash from './PeerShareSplash';
// Na raiz da tela: return carregando ? <PeerShareSplash /> : <Home />;
// Desmontar a splash interrompe o ciclo. Não há timers nem arquivos externos.
import React, {useState} from 'react';
import {View, Svg, Path, Rect, Circle, motion} from '@ps5-react/core';

const BG = '#05070d',  // the app's canvas color
      BLUE = '#008aff', WHITE = '#ffffff';
const k = screen.width / 1920;
const unit = 0.36 * k;
const box = (x,y,w,h) => ({
  position:'absolute', left:(x+540)*unit, top:(y+750)*unit-76*k, width:w*unit, height:h*unit,
});

function Pad({side, stage}) {
  return (
    <motion.View style={box(side*205-320,side*219-210,640,420)}
      initial={{scale:1}} animate={{scale:stage===1 ? 0.97 : stage===2 ? (side===1 ? 1.06 : 1.04) : 1}}
      transition={{duration:stage===2 ? (side===1 ? 0.168 : 0.192) : 0.192, ease:'easeInOut'}}>
      <Svg width={640*unit} height={420*unit} viewBox="-320 -210 640 420">
        <Path fill={side===1 ? BLUE : WHITE} d="M0 -171 H66 C94 -171 83 -198 146 -198 C206 -198 230 -157 260 -76 C309 56 312 198 240 198 C166 198 174 72 80 72 H-80 C-174 72 -166 198 -240 198 C-312 198 -309 56 -260 -76 C-230 -157 -206 -198 -146 -198 C-83 -198 -94 -171 -66 -171 Z"/>
        <Rect x={-163} y={-117} width={46} height={138} rx={17} fill={BG}/>
        <Rect x={-209} y={-71} width={138} height={46} rx={17} fill={BG}/>
        <Circle cx={142} cy={-96} r={25} fill={BG}/>
        <Circle cx={94} cy={-48} r={25} fill={BG}/>
        <Circle cx={190} cy={-48} r={25} fill={BG}/>
        <Circle cx={142} cy={0} r={25} fill={BG}/>
      </Svg>
    </motion.View>
  );
}

// "PeerShare" in curves, so no font is needed. The engine draws at most 1024 ops and 16 shapes per
// <Svg>, so the letters are split over three <Svg>s laid over the same box as the arrows.
const WORD = [
  "M-431.97 777.78V645.45H-377.52Q-365.05 645.45 -355.5 650.46Q-345.95 655.47 -340.56 664.54Q-335.18 673.61 -335.18 686.09V688.74Q-335.18 701.03 -340.75 710.19Q-346.33 719.36 -355.88 724.37Q-365.42 729.38 -377.52 729.38H-407.01V777.78ZM-407.01 706.7H-379.98Q-371.1 706.7 -365.61 701.78Q-360.13 696.87 -360.13 688.36V686.47Q-360.13 677.96 -365.61 673.05Q-371.1 668.13 -379.98 668.13H-407.01Z",
  "M-279.03 780.42Q-293.02 780.42 -303.7 774.47Q-314.38 768.51 -320.34 757.64Q-326.29 746.77 -326.29 732.03V729.76Q-326.29 715.01 -320.43 704.14Q-314.57 693.27 -303.98 687.32Q-293.4 681.36 -279.41 681.36Q-265.61 681.36 -255.4 687.51Q-245.19 693.65 -239.52 704.52Q-233.85 715.39 -233.85 729.76V737.89H-302.09Q-301.72 747.53 -294.91 753.58Q-288.1 759.63 -278.27 759.63Q-268.25 759.63 -263.53 755.28Q-258.8 750.93 -256.34 745.64L-236.87 755.85Q-239.52 760.76 -244.53 766.53Q-249.54 772.3 -257.86 776.36Q-266.18 780.42 -279.03 780.42ZM-301.9 720.12H-258.05Q-258.8 711.99 -264.57 707.08Q-270.33 702.16 -279.6 702.16Q-289.24 702.16 -294.91 707.08Q-300.58 711.99 -301.9 720.12Z",
  "M-174.68 780.42Q-188.67 780.42 -199.35 774.47Q-210.03 768.51 -215.98 757.64Q-221.94 746.77 -221.94 732.03V729.76Q-221.94 715.01 -216.08 704.14Q-210.22 693.27 -199.63 687.32Q-189.04 681.36 -175.06 681.36Q-161.26 681.36 -151.05 687.51Q-140.84 693.65 -135.17 704.52Q-129.5 715.39 -129.5 729.76V737.89H-197.74Q-197.36 747.53 -190.56 753.58Q-183.75 759.63 -173.92 759.63Q-163.9 759.63 -159.18 755.28Q-154.45 750.93 -151.99 745.64L-132.52 755.85Q-135.17 760.76 -140.18 766.53Q-145.19 772.3 -153.5 776.36Q-161.82 780.42 -174.68 780.42ZM-197.55 720.12H-153.69Q-154.45 711.99 -160.22 707.08Q-165.98 702.16 -175.24 702.16Q-184.89 702.16 -190.56 707.08Q-196.23 711.99 -197.55 720.12Z",
  "M-113.05 777.78V684.01H-89.61V694.6H-86.2Q-84.12 688.93 -79.3 686.28Q-74.48 683.63 -68.06 683.63H-56.71V704.81H-68.43Q-77.51 704.81 -83.37 709.63Q-89.23 714.45 -89.23 724.47V777.78Z",
  "M2.27 780.42Q-13.04 780.42 -24.76 774.94Q-36.49 769.46 -43.1 759.25Q-49.72 749.04 -49.72 734.68V729.38H-25.14V734.68Q-25.14 746.59 -17.77 752.54Q-10.4 758.5 2.27 758.5Q15.12 758.5 21.46 753.39Q27.79 748.29 27.79 740.35Q27.79 734.86 24.67 731.46Q21.55 728.06 15.6 725.88Q9.64 723.71 1.13 721.82L-3.21 720.88Q-16.82 717.85 -26.56 713.22Q-36.3 708.59 -41.5 701.03Q-46.69 693.46 -46.69 681.36Q-46.69 669.27 -40.93 660.66Q-35.16 652.06 -24.67 647.43Q-14.18 642.8 0 642.8Q14.18 642.8 25.24 647.62Q36.3 652.44 42.63 661.99Q48.96 671.53 48.96 685.9V691.57H24.39V685.9Q24.39 678.34 21.46 673.71Q18.53 669.08 13.04 666.9Q7.56 664.73 0 664.73Q-11.34 664.73 -16.73 668.98Q-22.12 673.24 -22.12 680.61Q-22.12 685.52 -19.57 688.93Q-17.01 692.33 -11.91 694.6Q-6.81 696.87 1.13 698.57L5.48 699.51Q19.66 702.54 30.15 707.26Q40.64 711.99 46.51 719.74Q52.37 727.49 52.37 739.59Q52.37 751.69 46.22 760.86Q40.08 770.03 28.83 775.23Q17.58 780.42 2.27 780.42Z",
  "M66.92 777.78V645.45H90.74V695.54H94.14Q95.66 692.52 98.87 689.49Q102.08 686.47 107.47 684.48Q112.86 682.5 121.18 682.5Q132.14 682.5 140.37 687.51Q148.59 692.52 153.13 701.31Q157.66 710.1 157.66 721.82V777.78H133.84V723.71Q133.84 713.12 128.65 707.83Q123.45 702.54 113.81 702.54Q102.84 702.54 96.79 709.82Q90.74 717.09 90.74 730.14V777.78Z",
  "M207.76 780.42Q197.74 780.42 189.8 776.93Q181.86 773.43 177.23 766.72Q172.6 760.01 172.6 750.37Q172.6 740.72 177.23 734.2Q181.86 727.68 190.08 724.37Q198.31 721.06 208.89 721.06H234.6V715.77Q234.6 709.15 230.45 704.9Q226.29 700.65 217.21 700.65Q208.33 700.65 203.98 704.71Q199.63 708.78 198.31 715.2L176.38 707.83Q178.65 700.65 183.66 694.69Q188.67 688.74 197.08 685.05Q205.49 681.36 217.59 681.36Q236.12 681.36 246.89 690.63Q257.67 699.89 257.67 717.47V752.45Q257.67 758.12 262.96 758.12H270.52V777.78H254.64Q247.65 777.78 243.11 774.37Q238.57 770.97 238.57 765.3V765.11H234.98Q234.23 767.38 231.58 771.07Q228.93 774.75 223.26 777.59Q217.59 780.42 207.76 780.42ZM211.92 761.14Q221.94 761.14 228.27 755.57Q234.6 749.99 234.6 740.72V738.83H210.6Q203.98 738.83 200.2 741.67Q196.42 744.51 196.42 749.61Q196.42 754.71 200.39 757.93Q204.36 761.14 211.92 761.14Z",
  "M283.19 777.78V684.01H306.63V694.6H310.03Q312.11 688.93 316.93 686.28Q321.75 683.63 328.18 683.63H339.52V704.81H327.8Q318.73 704.81 312.87 709.63Q307.01 714.45 307.01 724.47V777.78Z",
  "M396.05 780.42Q382.06 780.42 371.38 774.47Q360.7 768.51 354.74 757.64Q348.79 746.77 348.79 732.03V729.76Q348.79 715.01 354.65 704.14Q360.51 693.27 371.1 687.32Q381.68 681.36 395.67 681.36Q409.47 681.36 419.68 687.51Q429.89 693.65 435.56 704.52Q441.23 715.39 441.23 729.76V737.89H372.99Q373.36 747.53 380.17 753.58Q386.97 759.63 396.81 759.63Q406.82 759.63 411.55 755.28Q416.28 750.93 418.73 745.64L438.21 755.85Q435.56 760.76 430.55 766.53Q425.54 772.3 417.22 776.36Q408.9 780.42 396.05 780.42ZM373.17 720.12H417.03Q416.28 711.99 410.51 707.08Q404.75 702.16 395.48 702.16Q385.84 702.16 380.17 707.08Q374.5 711.99 373.17 720.12Z",
];

const Artwork = React.memo(function Artwork() {
  return (
    <View style={box(-520,-422,1040,1240)}>
      <Svg width={1040*unit} height={1240*unit} viewBox="-520 -422 1040 1240">
        <Path d="M164 -362 A167 167 0 0 1 331 -195 V-146" stroke={WHITE} strokeWidth={69} fill="none"/>
        <Circle cx={164} cy={-362} r={34.5} fill={WHITE}/>
        <Path d="M255 -149 H407 Q429 -149 414 -129 L343 -36 Q331 -20 319 -36 L248 -129 Q233 -149 255 -149Z" fill={WHITE}/>
        <Path d="M-164 362 A167 167 0 0 1 -331 195 V146" stroke={BLUE} strokeWidth={69} fill="none"/>
        <Circle cx={-164} cy={362} r={34.5} fill={BLUE}/>
        <Path d="M-255 149 H-407 Q-429 149 -414 129 L-343 36 Q-331 20 -319 36 L-248 129 Q-233 149 -255 149Z" fill={BLUE}/>
      </Svg>
      {[0, 3, 6].map(from => (
        <View key={from} style={{position: 'absolute', left: 0, top: 0}}>
          <Svg width={1040*unit} height={1240*unit} viewBox="-520 -422 1040 1240">
            {WORD.slice(from, from + 3).map(d => <Path key={d} fill={WHITE} d={d}/>)}
          </Svg>
        </View>
      ))}
    </View>
  );
});

// Tempo em ms, distância da frente, comprimento do rastro e raio.
// A extremidade de trás acompanha a mesma curva e alcança a frente na ponta.
const keys = [
  [0,0,0,0], [90,40,40,34], [180,89,89,34.5],
  [270,139,100,34.5], [360,188,100,34.5], [450,238,100,34.5],
  [540,285,100,34.5], [645,311,60,34], [768,322,11,24],
  [816,357,0,24], [1008,466,0,21], [1200,504,0,0],
];
const count = keys.length-1;
const arc = 167*Math.PI/2;
const motionUnit = 0.36*1280/1920;
const dots = [0,1,2,3,4,5,6,7,8,9,10];

// É calculado uma vez. O motor interpola os trechos entre esses pontos.
function track(side) {
  return keys.map(([,front,length,r]) => dots.map(i=>{
    const distance = front-length*i/10;
    const angle = Math.min(distance,arc)/167;
    const x = 164+167*Math.sin(angle);
    const y = -195-167*Math.cos(angle)+Math.max(0,distance-arc);
    return {x:side*x*motionUnit, y:side*y*motionUnit, scale:r/35};
  }));
}
const forward = track(1), backward = track(-1);

function Pulse({side, step, next}) {
  const path = side===1 ? forward : backward;
  const duration = (keys[step+1][0]-keys[step][0])/1000;
  return dots.map(i=>(
    <motion.View key={i} style={box(-36,-36,72,72)}
      initial={path[0][i]} animate={path[step+1][i]}
      transition={{duration,ease:'linear'}}
      onAnimationComplete={i===0 ? next : undefined}>
      <Svg width={72*unit} height={72*unit} viewBox="0 0 72 72">
        <Circle cx={36} cy={36} r={35} fill={side===1 ? BLUE : WHITE}/>
      </Svg>
    </motion.View>
  ));
}

// onCycle runs each time a full cycle (both pulses) ends, so the caller can leave on a cycle boundary.
export default function PeerShareSplash({onCycle}) {
  const [phase,setPhase] = useState(0);
  const side = phase<count ? 1 : -1;
  const step = phase%count;
  const time = keys[step][0];
  // Compressão antecipada, expansão na chegada e retorno durante a troca seguinte.
  const stage = time>=1008 ? 2 : time>=816 ? 1 : 0;
  return (
    <View style={{flex:1,backgroundColor:BG,alignItems:'center',justifyContent:'center'}}>
      <View style={{width:1080*unit,height:1500*unit}}>
        <Artwork/>
        <Pad side={-1} stage={side===-1 ? stage : 0}/>
        <Pad side={1} stage={side===1 ? stage : 0}/>
        <Pulse key={side} side={side} step={step} next={()=>{ if (phase===2*count-1) onCycle?.(); setPhase((phase+1)%(2*count)); }}/>
      </View>
    </View>
  );
}
