#import "../lib.typ": article, author-meta

#show: article.with(
  title: "Assignment 1 INFOMAGR - Acceleration Structures",
  authors: (
    "Ilia Kudriashov": author-meta(
      name: "Ilia Kudriashov",
      alias: [Ilia Kudriashov (1080326)],
      "UU"
    ),
    "Reza Faiz Abdillah Tino Saputra": author-meta(
      name: "Reza Faiz Abdillah Tino Saputra",
      alias: [Reza Faiz Abdillah Tino Saputra (1234567)],
      "UU"
    )
  ),
  affiliations: (
    "UU": "Utrecht University"
  ),
  template: (
    // names only, no superscript letters
    author: authors => {
      show: block.with(width: 100%)
      authors.map(a => a.name).join(", ")
    },
    // addresses only, no superscript letters
    affiliation: affiliations => {
      show: block.with(width: 100%)
      set text(size: 1em)
      set par(leading: 0.4em)
      affiliations.join(linebreak())
    },
  ),
)

= Assignment Description and Goals

The goal of this assignment is to experiment with acceleration structures. We will be analyzing the performance of different acceleration structures and their impact on ray tracing. The assignment will involve implementing and testing various acceleration techniques, such as bounding volume hierarchies (BVH), _kd_-trees and Octrees, to understand their strengths and weaknesses in different scenarios.

== BVH

#lorem(50)

== _kd_-tree

#lorem(80)

== Octree

#lorem(80)

#bibliography("./ref.bib")
