# UI guide

What makes an interface good and what makes it feel polished, gathered from the
sources at the end and applied to Speecher: a desktop settings and history app
used with a mouse and keyboard, and a popup that appears over other people's
work many times a day.

Use it to judge a change. `src/frontend/quick/DESIGN.md` says how Speecher's own
parts look and which control to use; where the two disagree, fix one of them.

## The short version

1. The fastest-feeling interface answers in the same frame. Motion has to earn
   its delay.
2. Space shows what belongs together. Lines and boxes are for when space can't.
3. One thing on a screen is most important. Quiet the rest rather than making
   it louder.
4. The same thing looks and behaves the same everywhere.
5. Remove every word, line, badge and icon nobody would miss.

## Motion

### Does it move at all?

Ask in this order and stop at the first yes.

| Question | Answer |
|---|---|
| Did the keyboard start it? | No motion [1] |
| Is it seen many times a day (hover, press, focus, tabs, pages, menus, list selection, search)? | No motion [1][2][3][4] |
| Would anything be harder to follow without it? If not, | No motion [1][4] |
| Is it large, rare, or arriving on its own (a panel, a dialog, a notice)? | Short motion |
| Is it live data or work in progress (a sound level, a download)? | It moves because the data does |

"It would look nicer" isn't a reason. Speeding a frequent animation up doesn't
fix it; removing it does [3].

### When it does move

- Feedback is about 100 ms, a panel or dialog 150 to 200 ms, and nothing in the
  interface passes 300 ms [1][2][5]. Too long is the usual mistake, not too
  short [5].
- Leaving is faster than arriving [5].
- Ease out. Linear is only for a countdown, a spinner or progress [5].
- No overshoot on controls. A bounce says "look at me" about something the
  person already did.
- Move one property. A fade, a slide, a scale and a blur together read as an
  effect rather than a change.
- One thing moves at a time. A row that changes doesn't also roll its number,
  pop its icon and slide its button.
- Never make anyone wait for it: input works from the first frame, and a new
  change takes over from the old one [3][4].
- Text and numbers change in place at once. Letters that roll can't be read
  while they do. Use tabular figures so a clock doesn't shift [2].
- A theme change is one repaint, not a hundred fades [2].
- What loops stops when it can't be seen [2].
- Motion is never the only sign of something [4], and reduced motion drops all
  travel [6].

## Space

- Use the scale (4, 8, 12, 16, 20, 24, 32). A value off it needs a reason.
- Space inside a group is clearly smaller than space around it. If the two are
  close, the grouping is lost [7][8].
- A heading sits closer to what it names than to what comes before it [7].
- Label to its field is less than field to the next label [7].
- Padding looks even, not just measures even: text carries its own room above
  and below, so vertical padding is usually a little less than horizontal.
- Buttons in a row are 8 apart, a surface's edge is 16 from its text [9].
- Don't fill the width because it is there. A control is as wide as what it
  holds; a line of text is 45 to 75 characters [8].
- Density is a choice. A list someone scans can be tight; a form someone fills
  in needs air.

## Alignment

- Everything lines up with something. Count the left edges on a page: each one
  more is noise.
- Titles, card text and rows share one left edge, and controls one right edge.
- Icons are centred on the first line of the text beside them, and mixed text
  sizes share a baseline [8].
- Numbers that are compared align right [8].
- Corners inside corners: inner radius is the outer radius less the gap.

## Hierarchy

- Size, weight and colour each carry rank. Use one or two of them, not all [8].
- Two or three inks and two weights are enough [8].
- To make something stand out, quiet what competes with it [8].
- One primary button per view. A destructive action is only loud where it is
  the question being asked [8].
- Labels are quieter than values, and go away where the value explains itself
  ("12 files", not "Files: 12") [8].

## Lines, boxes and colour

- Before a border, try space, then a change of background [8]. Don't use two of
  them for one edge.
- No card in a card.
- Colour means something: what can be pressed, what is chosen, what failed.
  Never the only sign of it [8].
- A badge is for the exception. When every row has one, none stands out.
- A resting page has few accents. Squint: what is left should be what matters.
- Text reads at 4.5:1, control edges and icons at 3:1, in both themes.

## Controls

- A control looks like what it does and says so before it is hovered. What
  shows only on hover also shows on keyboard focus.
- Targets are at least 24 by 24, or spaced as if they were [10].
- A row has one main control, two at most [11]. More goes in a menu or an
  editor.
- Pressing a row does what its control does [11], and a row that leads
  somewhere ends in a chevron [11].
- A setting takes effect at once, with no Save [12].
- A disabled control says why next to it [12].
- Feedback shows where the action was: a check on the copy button, not a notice
  in a corner [2].
- Weight doesn't change on hover or selection, since that shifts the text [2].
- Pressing one thing never moves another out from under the pointer.
- An empty state says what goes there and offers the way to add it [2].
- Destructive actions can be undone, or ask first.

## Settings

- Group what is related under a short heading and leave a real gap between
  groups [7][12].
- Common settings first, rare ones behind one fold and never two [12].
- Fewer settings with better defaults beats better arranged settings [12].
- A title names the setting. Help adds what the title can't say, or isn't
  there.
- One column, top to bottom, with a readable width [12].

## Words

- Say what it is or does. No taglines, no narration of what is on screen.
- Buttons are verbs that name the result: "Delete recording", not "OK".
- An error says what happened and what to do next.
- One name per thing, everywhere. Sentence case.

## Checking a page

Look at it, don't only read the code.

1. Squint. Is the most important thing the first thing?
2. Trace the left and right edges. How many are there?
3. Cover each line, border, icon and badge. Does anything get worse?
4. Compare the gaps inside and between groups.
5. Click through it fast, then do it with the keyboard. Does anything lag,
   slide or make you wait?
6. Do the thing you do most ten times in a row. What starts to annoy?
7. Try long names, no entries, many entries, an error, and a narrow window.
8. Do it all again in the other theme.

## Rating

| Score | Meaning |
|---|---|
| 10 | Nothing to remove, nothing out of place |
| 9 | Would ship from a team known for its polish; what's left is taste |
| 7 to 8 | Solid, with a few things a careful user would notice |
| 5 to 6 | Works, but looks unconsidered in places |
| Under 5 | Gets in the way |

A deduction names the place and what it costs the person using it.

## Sources

1. Emil Kowalski, [You don't need animations](https://emilkowal.ski/ui/you-dont-need-animations)
2. Rauno Freiberg, [Web interface guidelines](https://github.com/raunofreiberg/interfaces)
3. Rauno Freiberg, [Invisible details of interaction design](https://raunofreiberg.com/craft/interaction-design)
4. Apple, [Human Interface Guidelines: Motion](https://developer.apple.com/design/human-interface-guidelines/motion)
5. Nielsen Norman Group, [Executing UX animations: duration and motion characteristics](https://www.nngroup.com/articles/animation-duration/)
6. W3C, [WCAG 2.2: Animation from interactions](https://www.w3.org/WAI/WCAG22/Understanding/animation-from-interactions.html)
7. Nielsen Norman Group, [Proximity principle in visual design](https://www.nngroup.com/articles/gestalt-proximity/)
8. Adam Wathan and Steve Schoger, [Refactoring UI](https://refactoringui.com/), read through [a summary](https://www.sglavoie.com/posts/book-summary-refactoring-ui/)
9. Microsoft, [Content layout and spacing](https://learn.microsoft.com/en-us/windows/apps/design/basics/content-basics)
10. W3C, [WCAG 2.2: Target size (minimum)](https://www.w3.org/WAI/WCAG22/Understanding/target-size-minimum.html)
11. GNOME, [Human Interface Guidelines: Boxed lists](https://developer.gnome.org/hig/patterns/containers/boxed-lists.html)
12. Microsoft, [Guidelines for app settings](https://learn.microsoft.com/en-us/windows/apps/design/app-settings/guidelines-for-app-settings)
