// If you are looking for a way to compile this document into PDF please refer to the Typst documentation.
// https://github.com/typst/typst

#import "@preview/charged-ieee:0.1.4": ieee

#show: ieee.with(
  title: [INFOMAGR 2026 Assignment 1\
  Acceleration Structures],
  abstract: [
    This is a report for the first assignment of the INFOMAGR (Advanced Computer Graphics) course for Game and Media Technology students at Utrecht University.
    The goal of this assignment is to experiment with acceleration structures for efficient ray/geometry intersection in path tracing. In this particular assignment, we focus on three acceleration structures: Bounding Volume Hierarchy (BVH), _kd_-tree, and BIH. Our focus will be mainly analyzing their performance in terms of traversal steps and intersection tests, and discuss the trade-offs between them. Credits to Matt Pharr, Wenzel Jakob, and Greg Humphreys for the original PBRT codebase, which we used as a starting point for our implementation (https://github.com/mmp/pbrt-v3/). 
  ],
  authors: (
    (
      name: "Ilia Kudriashov",
      department: [1080326],
      organization: [Utrecht University],
      location: [Utrecht, Netherlands],
      email: "i.kudriashov@students.uu.nl"
    ),
    (
      name: "Reza Faiz Abdillah Tino Saputra",
      department: [8248222],
      organization: [Utrecht University],
      location: [Utrecht, Netherlands],
      email: "r.rezafaizabdillahtinosaputra@students.uu.nl"
    ),
  ),
  bibliography: bibliography("literature.bib"),
)

// Figure layout: compact floats, readable captions
#set place(clearance: 0.9em)
#set figure(gap: 0.45em)
#show figure.caption: set text(size: 10pt)
#show figure: set block(breakable: false)

= Assignment Description and Goals

In this assignment, we are tasked with implementing and analyzing three different acceleration structures for ray tracing: Bounding Volume Hierarchy (BVH), _kd_-tree, and BIH. We started from pbrt-v4, which already contains a BVH and a kd-tree, so the division of labor will be as follows: Ilia Kudriashov expanded the render data collection tools as per assignment requirements and implemented 4-wide BVH and BIH, while Reza Faiz implemented the SAH modifications and written the project report. The goal of this assignment is to compare the measurements between differents acceleration structures in terms of traversal steps and intersection tests, and to discuss the trade-offs between them.


== Data Collection and Instrumentation

Since many of the statistics tools are already implemented, we will be expanding the system statistics to include the type of ray and record how much work the acceleration structure needs to answer it. We use this work as our measure of efficiency with the assumption of less work generally equals to faster rendering, although we did not verify this.

For every ray, we count two things:
- *Node visits*: the number of nodes of the acceleration structure that the traversal processes before it can answer the ray, including leaves. This is the number of traversal steps. For the BVH, every node whose bounding box is tested counts as one visit. For example, in the 4-wide BVH case this means that each of a node's up to four children counts separately.
- *Triangle tests*: the number of times a ray is tested against a triangle. Only triangles are counted whil other shapes, such as the curves and spheres in some scenes, are not.

We also record the counts separately for three types of rays:
- *Camera to surface* (primary rays): the first ray of each path, from the camera to the first surface it hits.
- *Surface to light* (shadow rays): rays from the first surface hit towards a light, to check whether that point is lit. pbrt only sends these from surfaces that are not perfectly smooth, so no shadow rays are recorded from glass or mirror-like surfaces. These rays only need to find any hit, not the closest one, so their traversal can stop early.
- *Surface to surface* (diffuse rays): every ray after the first hit along a path. At each hit, the material decides the direction of the next ray, and we count all of these rays together, whatever the material is including: diffuse reflection in a random direction, glossy or mirror reflection, refraction through glass, and scattering inside a medium.

We then save the results in two forms:
- *Per pixel*: for every pixel, the total node visits and triangle tests of each ray type, and the number of rays of that type. Dividing the two gives the average cost per ray for that pixel, which we show as heat maps and histograms.
- *Per ray*: for every ray type, the average, minimum and maximum cost over all rays in the image, which pbrt writes to its statistics file.

In this report, we will be performing the experiments on four scenes: LTE Orb, Dambreak, Crown, and San Miguel. The reasons for pciking these particular scene will be explained in detail in the next scene.

== Comparison Between BVH Variations / Splitting Strategies

In this sections, we will be comparing four variations of the BVH : 
- *bvh-sah3*: a binned SAH build with 12 bins. PBRT's default SAH only tries the longest axis and we modified it to try all three axes and pick the split with the lowest cost. Otherwise it uses the same cost model as PBRT. The split is estimated to cost half a triangle test for visiting the node, plus the number of triangles on each side weighted by the share of the parent's surface area that side covers. A node with at most four triangles becomes a leaf when this estimate is not lower than the number of its triangles.
- *bvh4-sah3*: the same tree as bvh-sah3, but every second level is merged into its parent, so each node has up to four children. The leaves are exactly the same as in bvh-sah3.
- *bvh-middle*: each node is split at the middle of its bounding box along the longest axis.
- *bvh-equal*: each node is split so that both halves have the same number of triangles.

#figure(
  image("./images/sah3-rendering.png", width: 100%),
  caption: [The six views used in all experiments, rendered with bvh-sah3.],
  placement: auto,
  scope: "parent",
)<fig:bvh-sah-rendering>

As shown in figure @fig:bvh-sah-rendering, we use the same scenes for every comparison in this report. Each scene was chosen because its geometry is arranged differently:
- *LTE Orb* has about 5.2 million triangles in a few large, smooth meshes, with a lot of empty space around them.
- *Dambreak* has about 621,000 triangles. Almost all of them form the surface of the water, while the glass walls of the tank and the ground consist of a few very large triangles. The distribution of triangles in this scene is therefore very uneven. Both the water and the walls are refractive, which lets us see how the structures behave when most rays pass through several surfaces.
- *Crown* has about 3.5 million triangles spread over 786 small parts that sit close together, so many bounding boxes touch and overlap.
- *San Miguel* is a large courtyard scene with about 2.5 million unique triangles, featuring multiples objects that placed sparsely across the scene. The leaves of the tree and the plants are instanced and use alpha textures, so a ray that hits a see-through part of a leaf has to continue. Because the amount of work per ray depends strongly on what the camera sees, a single camera angle would not be representative of this scene, so we captured it from three camera angles: *courtyard*, *upstairs* and *in-tree*. We want to get an average acceleration structures performance for this scene by examining it from multiple camera angles.

To keep the render times manageable, all scenes were rendered with pbrt’s --quick option, which divides the resolution by four on each side, at 256 samples per pixel.

=== LTE Orb

#figure(
  image("./images/bvh - ball.png", width: 100%),
  caption: [LTE Orb scene BVH rendering heatmaps],
  placement: auto,
)<fig:bvh-ball-rendering>

@fig:bvh-ball-rendering shows the rendered image and the cost per pixel for each BVH version. The rendered images in the first column are identical, which shows that all four variations converse to the same image. The only difference between them is how much work it requires.

The triangle tests (third column) look almost the same for every version. But, the node test (second column) are noticeably different. The boundaries between different shades in these heat maps are straight lines and rectangles, which follow the edges of the bounding boxes. With bvh-sah3 and bvh4-sah3, the expensive areas stay close to the object and the background stays light, which boxes fit the geometry tightly, so rays in empty space are rejected after only a few tests. With bvh-middle, and even more with bvh-equal, large boxes reach far into the empty background, so even rays that only hit the floor have to visit many nodes. In every version, the most expensive pixels are on the edges of the objects.

In every variation, the most expensive pixels lie along the edges of the objects. A ray that passes close to an edge enters many boxes in front of the point it finally hits. Each of these boxes has to be traversed completely before the ray can discard it, and near an edge there are many of them.

#figure(
  image("images/ball - bvh plot distributions.png", width: 100%),
  caption: [LTE Orb: distribution of rays over their cost for each BVH variation. Distributions further to the left are cheaper. The horizontal axis is cut off at the 99th percentile.],
  placement: auto,
  scope: "parent",
)<fig:bvh-ball-plot-distributions>

@fig:bvh-ball-plot-distributions shows histograms of how the triangle-test distributions of all four variations closely match. The node distributions do not. For bvh-sah3 and bvh4-sah3, most pixels need only about 25 to 30 node visits per primary ray. The bvh-middle curve is shifted to the right, and bvh-equal  bvh-equal even further, which needs fewer than about 45 node visits. In the heat maps, the most expensive pixels lie along the object edges, so these outliers are most likely edge pixels. A better split methods makes the common rays cheaper, but it does not remove these outliers.

=== Dambreak

#figure(
  image("images/bvh - dambreak.png", width: 100%),
  caption: [Dambreak: rendered image (left), node visits per camera ray (middle) and triangle tests per camera ray (right) for each BVH variation. Darker means more work.],
  placement: auto,
) <fig:bvh-dambreak-rendering>

The camera-ray heat maps in @fig:bvh-dambreak-rendering mostly show the cost of finding the glass wall and the ground, not the water behind it. This is because the tank is made of glass that can cause the camera ray to stops at the front wall of the tank, since that is the first surface it hits. The water only becomes visible in the surface-to-surface heat maps, because those rays travel through the glass and into the water.

The node heat maps show the difference between the split methods even more clearly than in LTE Orb. With bvh-sah3 and bvh4-sah3, the whole image is light. While bvh-middle shows large rectangular regions that appears in front of and around the tank. The middle split cuts the bounding box of the whole scene in half, and because the ground reaches far outside the tank, the first splits are made in mostly empty space around the tank instead of through the water. With bvh-equal, the entire image is dark, including the background.

#figure(
  image("images/dambreak - bvh plot distributions.png", width: 100%),
  caption: [Dambreak: distribution of rays over their cost for each BVH variation. Distributions further to the left are cheaper. The horizontal axis is cut off at the 99th percentile.],
  placement: auto,
  scope: "parent",
) <fig:bvh-dambreak-plot-distributions>

The histograms in @fig:bvh-dambreak-plot-distributions shows how the cost per ray is spread over all pixels. A curve further to the left means that more pixels are cheap. For node visits, the difference between the split methods is very clear. With bvh-sah3 and bvh4-sah3, the primary-ray curves form tall, narrow peaks at about 20 to 30 node visits. The bvh-middle curve has its peaks further right, at about 45 to 55, with a small tail towards 100. The bvh-equal curve has no clear peak at all and spreads from about 45 to the end of the plotted range. Even the cheapest pixels with bvh-equal cost more than most pixels with SAH. Shadow rays and diffuse rays show the same pattern. For diffuse rays, bvh-sah3 and bvh4-sah3 curves peak just below 40 node visits followed by bvh-middle that is a little further right, while bvh-equal forms a wide hill between about 75 and 150.

Compared with LTE Orb, Dambreak shows that the gap between the split methods grows when the triangles are spread unevenly. In LTE Orb, bvh-equal visits about 1.7 times as many nodes per primary ray as bvh-sah3, but in Dambreak it is about 3.5 times as many. The 4-wide BVH gains only about 2 percent on our measure.

=== Crown

#figure(
  image("images/bvh - crown.png", width: 100%),
  caption: [Crown, same layout as @fig:bvh-ball-rendering.],
  placement: auto,
) <fig:bvh-crown-rendering>

In the node heat maps of @fig:bvh-crown-rendering, bvh-sah3 and bvh4-sah3 are pale except along the outlines of the arches and the rows of pearls. With bvh-middle, the crown itself becomes darker. With bvh-equal, the whole image is much darker, and especially the lower part of the image around the cushion the crown stands on. 

#figure(
  image("images/crown - bvh plot distributions.png", width: 100%),
  caption: [Crown: distribution of rays over their cost for each BVH variation. Distributions further to the left are cheaper. The horizontal axis is cut off at the 99th percentile.],
  placement: auto,
  scope: "parent",
) <fig:bvh-crown-plot-distributions>

The histograms in @fig:bvh-crown-plot-distributions show that Crown has a much longer tail compared to the other two scenes. For primary rays, the SAH curves form a tall, narrow peak at about 30 to 50 node visits, followed by a lower tail towards about 200. While the bvh-middle peak lies a little further right, the bvh-equal curve starts much further at about 120 and has its main peaks between about 130 and 160, then continues as a long, flat tail to more than 500 node visits. 

The shadow and diffuse rays show two separate groups of pixels. For shadow rays with SAH, there is a tall peak at about 25 to 30 node visits and a much lower, wide hump between about 60 and 200. For diffuse rays, there is a peak at about 20 and a wide hump around 100. With bvh-equal, the shadow-ray peak of both groups move far to the right, which is around 100, and the expensive group of diffuse rays spreads out to more than 300 node visits. The 4-wide BVH again gives only a small gain. In the histograms, its curves lie very slightly to the left of those of bvh-sah3, and in @fig:bvh-plot-means its average is a few percent lower.

In short, Crown shows how the split methods behave when the scene is made of many small objects close together. The SAH is again the clearly performs better, and the gap to bvh-equal is about as large as in Dambreak. But because the parts of the crown are packed so closely, some rays are expensive with every split method, and a better split method makes them cheaper without removing them.

=== San Miguel - Courtyard, In-tree, and Upstairs

#figure(
  image("images/bvh - courtyard.png", width: 100%),
  caption: [San Miguel, courtyard view, same layout as @fig:bvh-ball-rendering.],
  placement: auto,
) <fig:bvh-courtyard-rendering>

#figure(
  image("images/bvh - upstairs.png", width: 100%),
  caption: [San Miguel, upstairs view, same layout as @fig:bvh-ball-rendering.],
  placement: auto,
) <fig:bvh-upstairs-rendering>

#figure(
  image("images/bvh - intree.png", width: 100%),
  caption: [San Miguel, in-tree view, same layout as @fig:bvh-ball-rendering.],
  placement: auto,
) <fig:bvh-intree-rendering>

In all three views, the most expensive pixels are not the objects close to the camera, but the places where rays have to travel far through the scene. In the courtyard view from figure @fig:bvh-courtyard-rendering, the branches of the tree are light in the node maps indicating a ray hits a nearby branch and then stops early. The expensive areas are the arcades and the sky seen through the gaps between the branches, because those rays pass close to many branches and leaves before they hit something far away. The in-tree view in figure @fig:bvh-intree-rendering proves this even more, with the camera that is surrounded by branches, almost every ray passes close to several of them, and the building behind the branches is the darkest part of the image. In the upstairs view from figure @fig:bvh-upstairs-rendering, most of the image is light, because most rays hit the nearby walls, ceiling and columns of the gallery. Only the potted plants and the view through the arches into the garden are expensive.

The node heat maps follow the same idea but highlight different objects. The darkest areas are the edgos of leaves in the courtyard view, the edges of plants in the upstairs view, and the edges of thin branches in the in-tree view, together with the legs of the chairs and tables. These are all places where many small or thin triangles lie close together, and where a ray often passes right next to a triangle without hitting it, or hits a see-through part of a leaf and has to continue. The order of the split methods is the same as in the other scenes and in all three views with bvh-sah3 and bvh4-sah3 are the lightest, bvh-middle is darker, and bvh-equal is the darkest.

// San Miguel BVH histograms: all three together on one full-width page
#place(top, scope: "parent", float: true, clearance: 0pt)[
  #set figure(gap: 0.35em)
  #block(height: 100%, width: 100%)[#stack(spacing: 1fr,
    [#figure(
  image("images/courtyard - bvh plot distributions.png", height: 2.85in),
  caption: [Distribution of rays over their cost for each BVH variation in the courtyard view. Distributions further to the left are cheaper. The horizontal axis is cut off at the 99th percentile.],
) <fig:bvh-courtyard-plot-distributions>],
    [#figure(
  image("images/upstairs - bvh plot distributions.png", height: 2.85in),
  caption: [Distribution of rays over their cost for each BVH variation in the upstairs view. Similar axis details as @fig:bvh-courtyard-plot-distributions],
) <fig:bvh-upstairs-plot-distributions>],
    [#figure(
  image("images/intree - bvh plot distributions.png", height: 2.85in),
  caption: [Distribution of rays over their cost for each BVH variation in the in-tree view. Similar axis details as @fig:bvh-courtyard-plot-distributions],
) <fig:bvh-intree-plot-distributions>],
  )]
]

Even though all three views show the same building, the cost per ray is very different. For primary rays, @fig:bvh-plot-means shows that with SAH, the in-tree view needs about 230 node visits per ray, the courtyard view about 185, and the upstairs view about 145. The histograms in figure @fig:bvh-courtyard-plot-distributions, @fig:bvh-upstairs-plot-distributions, and @fig:bvh-intree-plot-distributions show the same difference in more detail. In the courtyard view, most primary rays with SAH need about 100 to 200 node visits, while in the in-tree view the SAH curve is much wider and reaches over 400. From figure @fig:bvh-plot-means we can also observer that the in-tree view also needs the most triangle tests, about 14 per primary ray, against about 8 for the courtyard view and about 5 for the upstairs view. The cost of a primary ray therefore depends strongly on what the camera sees: nearby, simple surfaces are cheap, and views through thin, complex geometry such as branches are expensive.

The shadow rays show a different order. Here the upstairs view is the most expensive (about 180 node visits per ray with SAH) and the in-tree view the cheapest (about 120), the opposite of the primary rays. Shadow rays start at the surfaces the camera sees. So a shadow ray probably has to objecs in front of the cameras first before reaching the light in the upstairs view. While in the in-tree view, most visible points lie on the branches outside, with a fairly open path to the sky.

The diffuse rays, on the other hand, cost about the same in all three views, which is about 145 to 150 node visits per ray with SAH. In the histograms, the SAH curves for diffuse rays form a narrow peak at about 150 in both the courtyard and the in-tree view. Diffuse rays leave the surfaces in all directions and explore the whole courtyard, no matter where the camera is, so their cost depends on the scene rather than on the viewpoint.

=== BVH Scene Rendering Comparison Conclusions

In conclusion, based from all previous experiments in different scenes and scenarios, we can conclude that San Miguel scene is the most expensive scene in our tests. We can also observer from figure @fig:bvh-plot-means, that with SAH, a primary ray needs about 145 to 230 node visits here, compared with about 30 in Dambreak, about 55 in LTE Orb and about 70 in Crown. The same holds for shadow and diffuse rays, and for triangle tests. San Miguel only has 2.5 million unique triangles compared to LTE Orb (about 5.2 million) and Crown (about 3.5 million), which means that what makes it expensive is how the geometry is arranged. In LTE Orb and Dambreak, most rays either miss the object or hit a large, smooth surface early. In San Miguel, many rays pass close to thin branches, leaves, chairs and columns before they hit something, and the see-through leaves make them continue even after a hit. The cost of a ray depends much more on this arrangement than on the number of triangles, which is what we expect from a tree structure, whose cost grows only slowly with the number of triangles.

#figure(
  image("images/plot means bvh.png", width: 100%),
  caption: [Average node visits (top) and triangle tests (bottom) per ray for the four BVH variations, for camera-to-surface, surface-to-light and surface-to-surface rays, in all six scenes.],
  placement: auto,
  scope: "parent",
) <fig:bvh-plot-means>

Figure @fig:bvh-plot-means shows the average cost per ray for all six views. Across all scenes, the order of the BVH variations never changes, showing that bvh-sah3 and bvh4-sah3 need the fewest node visits, bvh-middle more, and bvh-equal the most. How large the gap is depends on the scene. bvh-equal needs about 1.7 times as many node visits per primary ray as SAH in LTE Orb, about 2.2 to 2.8 times as many in the San Miguel views, and about 3.5 times as many in Crown and Dambreak. The gap is largest where the triangles are spread most unevenly. For example, in Dambreak almost all triangles are in the water, and in Crown they are packed into many small parts. Splitting by count ignores where the triangles are, and these scenes punish that most. The number of triangle tests, on the other hand, depends much less on the split method in any scene, so the main benefit of the SAH is that it reduces the number of nodes a ray has to visit. Finally, the 4-wide BVH gives a small but consistent gain of a few percent in every scene.

#pagebreak()

// LTE Orb and Crown heat maps: at the top of the page, section starts below Fig. 16
#place(top, scope: "parent", float: true, clearance: 1em)[
  #set figure(gap: 0.35em)
  #stack(spacing: 0.8em,
    [#figure(
  image("images/lte orb - BVH vs kd-tree vs BIH.png", width: 100%),
  caption: [LTE Orb: cost per ray for bvh-sah3 (top), the _kd_-tree (middle) and the BIH (bottom). Darker means more work.],
) <fig:kd-bih-lte>],
    [#figure(
  image("images/crown - BVH vs kd-tree vs BIH.png", width: 100%),
  caption: [Crown, same layout as @fig:kd-bih-lte.],
) <fig:kd-bih-crown>],
  )
]

== Comparison between SAH, _kd_-tree, and BIH

In this section, we compare our best BVH, bvh-sah3, with two other acceleration structures:

- *_kd_-tree*: the _kd_-tree that comes with pbrt-v4 @pbrt. It splits space with one plane per node and uses its own SAH-based cost model. Because it splits space instead of the list of triangles, a triangle that crosses a split plane is stored on both sides, and pbrt's version does not remember which triangles a ray has already tested, so the same triangle can be tested more than once.
- *BIH* (Bounding Interval Hierarchy): our own implementation, adapted from pbrt's BVH and _kd_-tree code. Like a BVH it splits the list of triangles, but each node only stores two planes along one axis: where the left child ends and where the right child begins. We choose these planes with a binned SAH cost (12 bins, all three axes) and allow up to four triangles per leaf, the same as our BVH.

We used the same six views and the same settings as for the BVH comparison. The rendered images look identical for all three structures, so all three find the same hits. In the heat maps below, each row is one structure, and the columns show node visits and triangle tests for primary, shadow and diffuse rays. In the heat maps below, each row is one structure, and the columns show node visits and triangle tests for primary, shadow and diffuse rays.

=== LTE Orb and Crown

In figure @fig:kd-bih-lte, the node maps of the BVH and the _kd_-tree look very similar: both are light in the background and dark only along the edges of the objects. A primary ray visits about 57 nodes with the BVH and about 67 with the _kd_-tree. The triangle maps are very different, however. The BVH's triangle maps are almost white, while the _kd_-tree's show dark, blotchy patches all over the sphere. These are places where many triangles are stored in several leaves next to each other, so a ray tests the same triangles again in every leaf it passes. A primary ray needs about 14 triangle tests with the _kd_-tree, against about 3 with the BVH. The BIH is darker than both in every column. Its node maps show large rectangular areas in the empty background, where the BVH's background stays light. Because a BIH node only limits its children along one axis, the space a child covers is much larger than its triangles, so a ray often enters children whose triangles it does not hit. A primary ray visits about 125 BIH nodes and tests about 28 triangles.

Figure @fig:kd-bih-crown also shows the same pattern, but the differences are larger. The _kd_-tree's node maps are again close to the BVH's (about 70 against 73 nodes per primary ray), but its triangle maps are dark along the arches, where many small parts sit close together and are stored in many leaves. The BIH's node maps are dark over the whole crown, and a primary ray visits about 195 nodes, more than two and a half times as many as with the BVH.

#figure(
  image("images/ball - plot distributions.png", width: 100%),
  caption: [LTE Orb rendering plot distributions],
  placement: auto,
  scope: "parent",
) <fig:orb-plot-distributions>

#figure(
  image("images/crown - plot distributions.png", width: 100%),
  caption: [Crown rendering plot distributions],
  placement: auto,
  scope: "parent",
) <fig:crown-plot-distributions>

The histograms in @fig:orb-plot-distributions and @fig:crown-plot-distributions show these differences per pixel. In both scenes, the BVH's triangle-test curves form a narrow peak close to zero for every ray type. The _kd_-tree's curves start close to zero as well, but are much wider, with a long tail to the right. The BIH's triangle curves have a clear peak at about 20 to 25 triangle tests for shadow and diffuse rays in both scenes, so for a large group of pixels the BIH does about ten times as much work as the BVH. For node visits, the _kd_-tree is close to the BVH. For example, LTE Orb has a group of pixels at about 15 node visits per primary ray, cheaper than the BVH's peak at about 30. These are rays in the empty background, which a _kd_-tree can skip quickly because its cells do not overlap. In Crown scene however, the BIH's node curves lie far to the right which means the primary rays start at about 75 and continue with a long tail more than 300.

=== Dambreak

#figure(
  image("images/dambreak - BVH vs kd-tree vs BIH.png", width: 100%),
  caption: [Dambreak scene rendering heatmaps. Starting from bvh-sah3 (top), the _kd_-tree (middle) and the BIH (bottom). Darker means more work.],
  placement: auto,
  scope: "parent",
) <fig:kd-bih-dambreak>

Dambreak is the scene where the _kd_-tree does worst. We can obbserve how the tank walls and ground consist of a few very large triangles, and every large triangle crosses many of the _kd_-tree's split planes, so it is stored in many leaves. In @fig:kd-bih-dambreak, the _kd_-tree's triangle map for primary rays is covered in vertical stripes and blocks, where these large triangles are tested again and again. A primary ray needs about 60 triangle tests with the _kd_-tree, against about 3 with the BVH, twenty times as many. The _kd_-tree also visits about twice as many nodes per primary ray as the BVH (about 62 against 29), which does not happen in any other scene.

The BIH needs about 41 triangle tests and about 81 node visits per primary ray. The primary ray heat maps show something interesting, the outline of the water is visible, even though primary rays stop at the glass wall in front of it.

#figure(
  image("images/dambreak - plot distributions.png", width: 100%),
  caption: [Dambreak rendering plot distributions],
  placement: auto,
  scope: "parent",
) <fig:kd-bih-dist-dambreak>

From the histograms @fig:kd-bih-dist-dambreak, the BVH's node curves for primary rays form a narrow peak at about 25 to 35, while the _kd_-tree's peaks lie at about 35 to 50 and the BIH's curve is spread widely between about 50 and 150. For diffuse rays, however, the _kd_-tree and the BVH both have their main peak at about 35 to 55 node visits, and on average the _kd_-tree visits slightly fewer nodes (about 41 against 46).

=== San Miguel

#figure(
  image("images/sanmiguel courtyard - BVH vs kd-tree vs BIH.png", width: 100%),
  caption: [San Miguel scene from Courtyard camera position rendering heatmaps. Starting from bvh-sah3 (top), the _kd_-tree (middle) and the BIH (bottom). Darker means more work.],
  placement: auto,
  scope: "parent",
) <fig:kd-bih-courtyard>

// San Miguel upstairs and in-tree heat maps: stacked at the top of one page, text continues below Fig. 23
#place(top, scope: "parent", float: true, clearance: 1em)[
  #set figure(gap: 0.35em)
  #stack(spacing: 0.8em,
    [#figure(
  image("images/sanmiguel upstairs - BVH vs kd-tree vs BIH.png", width: 100%),
  caption: [San Miguel scene from Upstairs camera position rendering heatmaps. Same layout as @fig:kd-bih-courtyard],
) <fig:kd-bih-upstairs>],
    [#figure(
  image("images/sanmiguel in tree - BVH vs kd-tree vs BIH.png", width: 100%),
  caption: [San Miguel scene from In-trees camera position rendering heatmaps. Same layout as @fig:kd-bih-courtyard],
) <fig:kd-bih-intree>],
  )
]

As can be seen from previous examples, San Miguel is the most complex scene, with thin branches, plants, furniture and arches. For most of the image, the kd-tree performs similarly to the BVH; in the upstairs view it even visits fewer nodes for most pixels. However, from figures @fig:kd-bih-courtyard, @fig:kd-bih-upstairs, and @fig:kd-bih-intree, the kd-tree's heat maps show very dark, isolated spots that mostly happened on the potted plants and flower boxes, and in the upstairs view also on the chandelier. These spots looks very contrast compared to the rest of the image, but there a primary ray visits more than twice as many nodes as with the BVH and does about 10 to 15 times as many triangle tests (about 125 to 260, against 10 to 20 for the BVH). We did not inspect the kd-tree's leaves in these regions, so we cannot say for certain why this happens. A likely reason is that these objects consist of many small triangles packed closely together, which either cross many split planes and are stored in many leaves, or make the kd-tree reach its depth limit and create leaves with many triangles. The BIH's maps are darker than the BVH's over almost the whole image, in every view.

// San Miguel courtyard and upstairs histograms: stacked at the bottom of one page, text above Fig. 24
#place(bottom, scope: "parent", float: true, clearance: 1em)[
  #set figure(gap: 0.35em)
  #stack(spacing: 0.8em,
    [#figure(
  image("images/courtyard - plot distributions.png", width: 100%),
  caption: [San Miguel scene from Courtyard camera position rendering plot distributions],
) <fig:kd-bih-dist-courtyard>],
    [#figure(
  image("images/upstairs - plot distributions.png", width: 100%),
  caption: [San Miguel scene from Upstairs camera position rendering plot distributions],
) <fig:kd-bih-dist-upstairs>],
  )
]

#figure(
  image("images/intree - plot distributions.png", width: 100%),
  caption: [San Miguel scene from In-trees camera position rendering plot distributions],
  placement: auto,
  scope: "parent",
) <fig:kd-bih-dist-intree>

The histograms shown in @fig:kd-bih-dist-courtyard, @fig:kd-bih-dist-upstairs, and @fig:kd-bih-dist-intree show a clear difference between primary rays and the other ray types. For primary rays, the BVH and the _kd_-tree have similar node curves, and the BIH's lie far to the right. From figure @fig:kd-bih-dist-intree where the in-tree view happened, the BIH's main peak is at about 450 to 500 node visits, against about 250 to 280 for the other two. For shadow and diffuse rays, however, the _kd_-tree's node curves lie slightly to the left of the BVH's in all three views. In the courtyard view, for example, the _kd_-tree's shadow-ray curve peaks at about 60 node visits, while the BVH's peaks at about 150. On average, the _kd_-tree visits fewer nodes for diffuse rays in all three San Miguel views, and fewer for shadow rays in the courtyard and in-tree views.

=== BVH, _kd_-tree, and BIH Comparison Results

#figure(
  image("images/plot means all.png", width: 100%),
  caption: [Average node visits (top) and triangle tests (bottom) per ray for bvh-sah3, the _kd_-tree and the BIH in all six views, for camera-to-surface, surface-to-light and surface-to-surface rays.],
  placement: auto,
  scope: "parent",
) <fig:all-plot-means>

@fig:all-plot-means summarises all six views. The clearest result is the number of triangle tests. With the BVH, a primary ray needs only about 3 to 15 triangle tests. The _kd_-tree needs about 14 to 60, between three and twenty times as many, and the BIH about 28 to more than 100. The BIH needs the most triangle tests in every view except Dambreak, where the _kd_-tree is worse. The same order holds for shadow and diffuse rays.

For node visits, the BVH and the _kd_-tree are close. For primary rays, the BVH visits slightly fewer nodes in most views, especially in Dambreak scene compared to the _kd_-tree that visits about twice as many. For diffuse rays, the _kd_-tree visits slightly fewer nodes than the BVH in five of the six views with the largest difference is in Crown scene (about around 60 against 90).

This results also shows where each structure has trouble. The _kd_-tree suffers most when large triangles cross many split planes, as in Dambreak, or when many small, overlapping objects such as plants and leaves are stored in many leaves, as in San Miguel. The BIH does more work in every scene, because its loose, one-axis bounds let rays enter many children whose triangles they do not hit.

== Conclusion
In our measurements, we arrive to the conclusion that the BVH with SAH is the best out of all the three structures used in this experiment. It needs by far the fewest triangle tests in every scene, and for primary rays it visits the fewest or close to the fewest nodes. The _kd_-tree is a close competitor in node visits, and is even slightly better for diffuse rays in most views, but because some scenes can contains triangles that are stored in many leaves, when tested again it needs three to twenty times as many triangle tests. Our BIH needs the most work in almost every case, because its nodes only limit their children along one axis. BIH and _kd_-tree nodes are cheaper to test than BVH nodes, but in our measurements this does not make up for the extra nodes and triangles they visit, so the BVH with SAH remains the most efficient structure overall.