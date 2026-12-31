# Storyboard for the airliner-above-clouds demo

Who this is for: whoever builds the airliner demo (`examples/plane_clouds`) and sets its cameras. The demo shows one airliner (about 4,800 triangles) above a broken deck of sunlit cumulus, with mountains (a 2,047-triangle terrain, 5.6 km long) showing through the gaps. It runs for 60 seconds in two modes: game mode at 60 frames a second, and cinema mode at 24 frames a second with film grain and bloom. The picture is 640 x 480 (4:3).

The page gives seven shots, each with a camera position, lens, move, aeroplane attitude, framing, length and cut. Camera positions are in metres and the lens is a horizontal field of view in degrees, so every shot can be typed straight into the demo.

## The seven shots at a glance

| # | Time | Shot | Mode |
|---|---|---|---|
| 1 | 0 to 9 s | Establishing shot: aeroplane above the sunlit deck, mountains through the gaps | Game and cinema |
| 2 | 9 to 16 s | Skim: low over the cloud tops, the aeroplane's shadow on the deck | Game; cinema adds a dip into the tops |
| 3 | 16 to 25 s | Bank and reveal: high, long lens, mountain appears in a gap | Game and cinema |
| 4 | 25 to 34 s | Orbit: the camera circles from front to rear, the light sweeps over the fuselage | Game and cinema |
| 5 | 34 to 43 s | Backlit: sun above the aeroplane, bloom on the cloud tops | Cinema first; plain in game mode |
| 6 | 43 to 51 s | Rear chase with a banked turn | Game and cinema |
| 7 | 51 to 60 s | Pull-back: the lens widens until the aeroplane is small on the whole deck | Game and cinema |

## 1. Conventions used on this page

- **Aeroplane axes.** The origin is the middle of the fuselage. **Ahead** is along the nose, **right** is the aeroplane's right wing, **up** is up. A camera position is written as right, up, behind, in metres, so a camera 90 m to the left, 8 m below and 30 m ahead is "right -90, up -8, behind -30".
- **Size of the aeroplane.** The numbers assume an airliner 40 m long with a 36 m wingspan. For a model of another length, multiply every distance by length / 40.
- **Sun.** One sun, fixed for the whole demo, at 240 degrees from the nose (clockwise seen from above: 0 is ahead, 90 is right), so it sits behind and to the left of the aeroplane. Its elevation is 28 degrees. The direction towards the sun, in right, up, ahead, is (-0.77, 0.47, -0.44). A camera on the aeroplane's left therefore has the sun behind its shoulder, and the left side of the aeroplane is lit.
- **Altitude.** "A" is the aeroplane's height above the top of the cloud deck.
- **Speed.** The aeroplane flies at 90 m/s in the demo, so 60 seconds cover 5.4 km, about the length of the terrain. The terrain runs along the flight path and ends in haze at the far end.
- **Horizon line.** Given as a fraction of the screen height measured from the top: 0 is the top edge, 1 the bottom.
- **Vertical field of view.** On a 4:3 picture it is about three quarters of the horizontal one (more exactly, tan(vertical / 2) = 0.75 x tan(horizontal / 2)).
- **Layer-equivalents (E).** A cost measure for the clouds, defined in section 2.
- **Cuts reset the world.** Each shot has its own start state (altitude, position on the terrain). Only the motions inside a shot are continuous, so the cut hides any jump.

## 2. What the chip does well and badly here

The cloud deck is a stack of alpha slices (flat textured sheets, one above another). Each slice is a translucent layer, and Holly has no early-out for translucent layers: every slice that covers a pixel is shaded there. The measured rate is 0.21 ms for each 10,000 covered pixels of a textured translucent layer (page 09, section 2.1), which is 6.3 ms for a layer that covers the whole 640 x 480 screen.

So the cloud cost is:

> E = (share of the screen that shows cloud) x (average number of slices a cloud pixel crosses)
> cost in ms = E x 6.3

E is the number of full-screen layers the clouds are worth. A 60 fps frame lasts 16.7 ms and a 24 fps frame lasts 41.7 ms. As a design budget (an estimate, not a measurement), game mode keeps E at or under 1.2 (about 7.5 ms) and cinema mode at or under 3.5 (about 22 ms), which leaves room for the aeroplane, the terrain and, in cinema mode, bloom (1.3 ms for the whole chain) and grain.

What this means for the shots:

| Fact about the slices | What to do |
|---|---|
| Seen from steeply above, many slices cover the same pixels, and the cost is highest. Seen from low, each slice covers a thin band | Use few slices (2 to 3) in the steep-down shot, and keep the camera low or the lens long where the deck fills the frame |
| A long lens makes the slices almost parallel on screen, so the gaps between them stay hidden and there is no visible parallax between layers | Use long lenses for the shots that look down on the deck |
| Slices seen at a grazing angle show their edges as stripes | Keep the camera at least two slice spacings above the top slice, fade the top slice out within 40 m of the camera, and use haze with distance |
| A low sun rakes the cloud tops, so every bump casts a shadow that shows its height | The 28-degree sun suits this: keep the camera on the sun side for the surface shots, so the raking light is seen from the lit side |
| The camera inside the slab makes slices cross the near plane and fill the screen | Only the cinema-mode dip does this, for about a second, and a white-out hides the pop |
| Terrain is opaque and cheap | Make gaps show terrain; every gap is cheaper than the cloud around it |

Two cheap helpers are worth adding. A soft dark patch drawn on the deck (the aeroplane's shadow, shifted away from the sun) costs one small layer (about 0.2 ms for 1 percent of the screen) and gives the eye a height cue. The terrain's own vertex colours can be baked darker under the cloud and brighter where the gaps are, which costs nothing at run time.

## 3. Real practice, and what is borrowed from it

The sources found are about air-to-air still photography and camera-ship cinematography. They do not give sun angles or exact spacing for airliners, so those parts of the storyboard come from the chip's needs and from general practice, and are marked as such below.

- **The camera aeroplane flies like a camera dolly.** Cinematography crews fly a business jet around the subject aeroplane in formation, with the pilot treating the jet as a dolly, and place it to use the light and the background. A camera pod on the nose, belly or wing gives other angles. Shots 1, 4 and 6 are dolly moves of this kind.
- **Lens and distance.** Photographers shoot a single aeroplane with a short telephoto (around 135 mm on a 70 to 200 mm zoom, a field of view of about 15 degrees on a full-frame sensor) and longer lenses to avoid distortion. A formation of three or more is shot with a normal lens from farther away. For a head-on shot the camera aeroplane flies ahead on the same heading and speed. Shots 1 and 4 (34 to 40 degrees) stay near the middle of this range, shot 3 (24 degrees) and shot 7's start (18 degrees) are the long-lens shots, and shot 2 (60 degrees) is the wide, close, fast-feeling one.
- **A steadier platform.** Airliner windows are steadier than light aircraft. The demo needs no hand-held shake; a slow, smooth drift reads as a camera aeroplane.
- **General practice, not found in the sources.** Airliner stills favour the sun behind the camera and a little to one side, a three-quarter view from slightly ahead of the wing, and a camera a few metres below the aeroplane so it stands against sky and not against the cloud behind it. Shots of 6 to 10 seconds suit a slow subject: an airliner has little motion on screen, so a cut faster than that has nothing to show.

## 4. The shots

Each shot lists the camera, lens, move, aeroplane attitude, framing, cost estimate, length and the cut. "Cloud against gap" is the share of the deck area that is cloud and the share that is open gap.

### Shot 1: establishing, the aeroplane above the sunlit deck (0 to 9 s, game and cinema)

What is seen: the aeroplane in the upper part of the picture against clear sky, a bright broken deck below with mountains in the gaps. This is the composition of the reference photograph.

| Item | Value |
|---|---|
| Camera | right -90, up -8, behind -30 (90 m to the left, 8 m below, 30 m ahead). Sun side: the sun is behind the camera's left shoulder |
| Lens | 40 degrees (a little over 49 mm full-frame) |
| Camera pitch | 2 degrees down |
| Move | Slow push-in from 90 m to 75 m sideways over the 9 s (1.7 m/s) |
| Aeroplane | Level, pitch +2 degrees, bank 0. Its flank is lit |
| Altitude A | 500 m |
| Horizon | 0.43 from the top. The aeroplane's centre is at 0.28, so the whole aeroplane stands in the sky |
| Cloud against gap | 65 percent cloud, 35 percent gap, gaps in the middle distance (2 to 5 km ahead) so the mountains show |
| Cost (estimate) | Cloud share of the screen 37 percent x 3 slices crossed = E 1.1, about 7 ms |
| Cut out | Hard cut to shot 2 on the aeroplane's position (it stays at the same place in the frame) |

### Shot 2: skim over the cloud tops (9 to 16 s, game; cinema adds a dip)

What is seen: the camera tails the aeroplane low over the tops, with the cloud sweeping underneath and the aeroplane's shadow on the deck. It shows the layers' depth through the rake of the low sun.

| Item | Value |
|---|---|
| Camera | right +14, up -12, behind 55, moving to right +24, up -12, behind 44 (a camera behind and slightly below the aeroplane, 23 m above the cloud tops) |
| Lens | 60 degrees (about 31 mm full-frame), wide, for speed |
| Camera pitch | 0 |
| Move | Closes in at 1.5 m/s and slides right at 1.5 m/s over the 7 s |
| Aeroplane | Level, pitch +1 degree, bank 0 |
| Altitude A | 35 m |
| Horizon | 0.5. The aeroplane's centre is at 0.24. The deck fills the lower half and its grazing slices show their depth in the first 100 m |
| Cloud against gap | 70 percent cloud, 30 percent gap (small gaps with terrain) |
| Shadow | A dark soft patch on the deck, about 66 m ahead-right of the aeroplane (35 m / tan 28 degrees, away from the sun). It is the strongest speed cue in the demo |
| Cinema dip | At 3 to 4.2 s the camera drops 48 m (to about 25 m inside the top of the slab) and rises again, with a white-out as the slices cross it. Cost at the lowest point is up to about 26 ms for 1.2 s, inside the cinema budget and not suited to game mode |
| Cost (estimate) | Game: cloud 35 percent x 2 slices = E 0.7, about 4.5 ms. Cinema: x 4 slices = E 1.4, about 9 ms |
| Cut out | Hard cut to shot 3, which opens with the aeroplane at the middle of the frame |

### Shot 3: bank and reveal, high and long (16 to 25 s, game and cinema)

What is seen: a high, flat look down on the aeroplane, which banks left; a mountain rises out of a gap beside the wing.

| Item | Value |
|---|---|
| Camera | right -40, up +60, behind 90 (40 m left, 60 m above, 90 m behind). Sun side: the sun is 30 degrees off straight behind the camera, so the top of the aeroplane and the deck are front-lit |
| Lens | 24 degrees (about 85 mm), long. It flattens the deck and hides the slice gaps |
| Camera pitch | 31 degrees down at the start, tilting a further 4 degrees down over the 9 s (0.45 degrees per second) |
| Move | The camera keeps its place relative to the aeroplane; the tilt is the only camera move |
| Aeroplane | Rolls left into a 12-degree bank over 3 s, holds 3 s, rolls out over 3 s. The heading changes by about 1.3 degrees a second, so the terrain turns slowly under the wing |
| Altitude A | 400 m |
| Horizon | Above the top of the frame; the picture is all deck and terrain. The aeroplane is at 0.5 and drifts up to 0.28 |
| Cloud against gap | 55 percent cloud, 45 percent gap. Place one gap with a lit peak under the left wing at the end |
| Cost (estimate) | Cloud 55 percent x 2 slices = E 1.1, about 7 ms. This is the steep shot, so the slice count is cut to 2 to 3 here |
| Cut out | Cut on the bank: the aeroplane is still banked as shot 4 begins, and rolls out in it |

### Shot 4: orbit, front to rear (25 to 34 s, game and cinema)

What is seen: the camera circles the aeroplane, 110 m away, from its left-front to its left-rear. The light sweeps over the fuselage and the lit tail comes into view.

| Item | Value |
|---|---|
| Camera | 110 m from the aeroplane, 6 m below it, on a circle from 320 to 230 degrees (clockwise from the nose) |
| Lens | 34 degrees |
| Camera pitch | 0 |
| Move | Orbit of 10 degrees a second over 9 s (a speed of about 19 m/s on the circle). The sun starts 80 degrees off the camera's line and finishes almost behind it, so the light goes from raking to flat |
| Aeroplane | Level, bank 0 (it rolls out of the bank carried over from shot 3 in the first second) |
| Altitude A | 300 m |
| Horizon | 0.5. The aeroplane's centre is at 0.38, against sky and horizon haze |
| Cloud against gap | 60 percent cloud, 40 percent gap |
| Cost (estimate) | Cloud 30 percent x 3 slices = E 0.9, about 5.8 ms |
| Cut out | Hard cut to shot 5 when the camera reaches the 230 degree position |

### Shot 5: backlit, sun above the aeroplane (34 to 43 s, cinema first)

What is seen: the camera is low and ahead of the aeroplane, looking back towards the sun. The aeroplane is a dark shape against the bright haze, the sun is near the top of the frame, and the cloud tops glow. This is the shot for the cinema mode's bloom.

| Item | Value |
|---|---|
| Camera | right +113, up -25, behind -65 (113 m right, 25 m below, 65 m ahead). It is on the side opposite the sun. Sun side: the sun is directly behind the aeroplane |
| Lens | 50 degrees (about 39 mm) |
| Camera pitch | 14 degrees up |
| Move | Slides right at 3 m/s over the 9 s (27 m) while turning to keep the aeroplane in frame. The sun drifts from directly above the fuselage to 12 degrees beside the tail |
| Aeroplane | Level, bank 0, pitch 0. It flies towards the camera and a little to the left of the frame |
| Altitude A | 200 m |
| Horizon | 0.86. The aeroplane is at 0.58 and the sun at 0.14 (the sun is 14 degrees above the centre of the frame) |
| Cloud against gap | 19 percent of the frame is deck: a bright strip with a few gaps and a rim of light on every slice edge |
| Bloom | The chain costs 1.3 ms. The sun and the cloud tops near it should be the only things bright enough to bloom |
| Cost (estimate) | Cloud 19 percent x 3 slices = E 0.6, about 3.7 ms, plus bloom 1.3 ms |
| Game mode | Plays the same camera with the bloom off. It reads as a silhouette against a bright sun and is cheap, so nothing else needs to change |
| Cut out | Hard cut to shot 6; the bloom is already fading over the last quarter second |

### Shot 6: rear chase with a banked turn (43 to 51 s, game and cinema)

What is seen: the camera follows the aeroplane from behind, slightly below it, as it banks right and rolls out.

| Item | Value |
|---|---|
| Camera | right -6, up -6, behind 45 (6 m left, 6 m below, 45 m behind). Sun side: the sun is on the left and behind, so the aeroplane's left side is lit |
| Lens | 50 degrees |
| Camera pitch | 0 |
| Move | The camera follows the aeroplane's heading with a half-second lag and does not roll with it, so the horizon stays level |
| Aeroplane | Rolls right to 20 degrees over 3 s, holds for 3 s, rolls out over 2 s. The heading turns about 2.3 degrees a second, 13 degrees in total |
| Altitude A | 250 m |
| Horizon | 0.5. The aeroplane's centre is at 0.30, against sky |
| Cloud against gap | 55 percent cloud, 45 percent gap, with the terrain ahead rising to the far end |
| Cost (estimate) | Cloud 27 percent x 2 slices = E 0.55, about 3.6 ms |
| Cut out | Dissolve into shot 7 in cinema mode (0.5 s), hard cut in game mode |

### Shot 7: pull-back finale (51 to 60 s, game and cinema)

What is seen: the camera starts close with a long lens and the lens widens as the camera drifts back, until the aeroplane is a small shape above the whole deck, with the mountains behind it, and its shadow falls on the cloud beside it.

| Item | Value |
|---|---|
| Camera | right -130, up +20, behind 0, drifting to behind 40 over the 9 s. Sun side: front-lit |
| Lens | 18 degrees (about 113 mm) widening to 40 degrees over the 9 s, eased at both ends |
| Camera pitch | 8.7 degrees down, held for the whole shot |
| Move | Drift back 4.4 m/s. The zoom is the main move |
| Aeroplane | Level, bank 0, pitch 0 |
| Altitude A | 180 m |
| Horizon | Above the frame at the start; enters from the top and settles at 0.22 at the end. The deck fills the lower 78 percent, and the aeroplane is at 0.5 |
| Cloud against gap | 60 percent cloud, 40 percent gap; the far end of the terrain disappears in haze |
| Shadow | On the deck about 340 m ahead-right of the aeroplane (180 m / tan 28 degrees), which keeps the white aeroplane readable against the bright deck |
| Cost (estimate) | Cloud 35 percent x 2 slices = E 0.7, about 4.5 ms |
| End | Cinema mode brightens the bloom to white over the last 1.5 s and ends. Game mode holds the last frame for 1 s and ends |

## 5. Cuts and rhythm

- **Length.** Shots run 7 to 9 seconds, for an aeroplane that moves little on screen. Cuts alternate between a camera close to the aeroplane (shots 2, 4 and 6) and a camera far from it (shots 1, 3, 5 and 7).
- **Screen direction.** In shots 1 and 4 the aeroplane flies from left to right across the frame, because the camera is on its left. Shots 3, 6 and 7 look from behind or above, so the direction does not conflict. Shot 5 is head-on, which is neutral. If shot 5 follows shot 4 without the head-on frame, the aeroplane would seem to reverse.
- **Light.** The sun is the same in every shot. The surface shots keep the camera on the sun side so the aeroplane's lit flank is visible; shot 5 is the only one that goes against the light.
- **Order of the cost.** The most expensive cloud shots (1 and 3) are early. The cheapest shots (5, 6 and 7) lead the demo to its end, where bloom and grain have the most to do in cinema mode.

## 6. Cloud cost for the whole run (estimate)

| Shot | Cloud share of the screen | Slices crossed | E | Cloud cost (ms) |
|---|---|---|---|---|
| 1 | 37 percent | 3 | 1.1 | 7.0 |
| 2, game | 35 percent | 2 | 0.7 | 4.5 |
| 2, cinema | 35 percent | 4 | 1.4 | 9.0 |
| 3 | 55 percent | 2 | 1.1 | 7.0 |
| 4 | 30 percent | 3 | 0.9 | 5.8 |
| 5 | 19 percent | 3 | 0.6 | 3.7 |
| 6 | 27 percent | 2 | 0.55 | 3.6 |
| 7 | 35 percent | 2 | 0.7 | 4.5 |

Shots 1 and 3 touch the 60 fps budget limit (E 1.2), so the aeroplane (4,800 triangles) and terrain (2,047 triangles) have little room beside them in those two shots. The slice counts above are budgets to design the cloud to, not measurements of the slice stack; the real counts follow once the slices exist.

## 7. What to look at on screen

1. The skim shot (2): the top slice's edge at a grazing angle. If stripes show, raise the camera by one slice spacing or lengthen the top slice's fade.
2. The steep shot (3): count the slices a typical cloud pixel crosses. If the cost exceeds 7.5 ms in game mode, drop to 2 slices.
3. The backlit shot (5): the sun and the cloud tops are the only pixels that should bloom; if the sky blooms too, lower the threshold.
4. The cinema dip (2): the white-out must cover the moment slices cross the near plane.

## References

- [Mike Fizer's tips on air-to-air photography (AvWeb)](https://avweb.com/features/mike-fizers-tips-on-air-to-air-photography/)
- [Air to air basics with Sigma's zoom lenses](https://blog.sigmaphoto.com/2016/air-to-air-basics-with-sigmas-zoom-lenses/?amp=1)
- [Behind the scenes with Wolfe Air and their flying camera platforms (Fstoppers)](https://fstoppers.com/gear/behind-scenes-wolfe-air-and-their-incredible-flying-camera-platforms-2524)
- [Behind the scenes of Air Canada's photo shoot in the sky (APEX)](https://apex.aero/articles/photos-behind-scenes-air-canadas-photo-shoot-sky)
- [How Alaska Airlines' Disney aeroplanes were filmed air-to-air](https://news.alaskaair.com/alaska-airlines/disney-air-to-air)
- Page 09 of this folder (layer cost rates), page 11 (bloom chain)
