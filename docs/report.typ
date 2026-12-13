// If you are looking for a way to compile this document into PDF please refer to the Typst documentation.
// https://github.com/typst/typst

#import "@preview/charged-ieee:0.1.4": ieee

#show: ieee.with(
  title: [INFOMAGR 2026 Assignment 1\
  Acceleration Structures],
  abstract: [
    This is a report for the first assignment of the INFOMAGR (Advanced Computer Graphics) course for Game and Media Technology students at Utrecht University.
    The goal of this assignment is to experiment with acceleration structures for efficient ray/geometry intersection in path tracing. In this particularar assignment, we focus on three acceleration structures: Bounding Volume Hierarchy (BVH), _kd_-tree, and Octree. We will analyze their performance in terms of rendering time and memory usage, and discuss the trade-offs between them. Credits to Matt Pharr, Wenzel Jakob, and Greg Humphreys for the original PBRT codebase, which we used as a starting point for our implementation (https://github.com/mmp/pbrt-v3/). 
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

= Assignment description and goals

In this assignment, we are tasked with implementing and analyzing three different acceleration structures for ray tracing: Bounding Volume Hierarchy (BVH), _kd_-tree, and Octree. Since majority of the task implementation has been completed from the repository, the division of labor will be as follows: Ilia Kudriashov implemented the Instrumentation, BFS flattening and 4-wide BVH, while Reza Faiz implemented the SAH modifications, BVH rendering and the project report. The goal of this assignment is to compare the performance of these acceleration structures in terms of rendering time and memory usage, and to discuss the trade-offs between them.

== Instrumentation

For the instrumentation, we will be investigating the number of ray/geometry intersection tests performed during rendering. This will allow us to measure the efficiency of each acceleration structure in reducing the number of intersection tests, which is a key factor in rendering performance. We will also be measuring the memory usage of each acceleration structure, as this can have a significant impact on performance, especially for large scenes.

== BVH

#lorem(50)

== _kd_-tree

#lorem(80)

== Octree

#lorem(80)