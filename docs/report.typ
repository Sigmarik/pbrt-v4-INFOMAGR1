// If you are looking for a way to compile this document into PDF please refer to the Typst documentation.
// https://github.com/typst/typst

#import "@preview/charged-ieee:0.1.4": ieee

#show: ieee.with(
  title: [INFOMAGR 2026 Assignment 1\
  Acceleration Structures],
  abstract: [
    This is a report for the first assignment of the IFOMAGR (Advanced Computer Graphics) course at Utrecht University.
    The goal of this assignment, as the name suggests, is to experiment with acceleration structures for efficient ray/geometry intersection in path tracing.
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

#lorem(50)

== BVH

#lorem(50)

== _kd_-tree

#lorem(80)

== Octree

#lorem(80)