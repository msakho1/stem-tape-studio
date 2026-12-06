import { describe, expect, it } from "vitest";
import {
  collapseAllLessons,
  lessonIdFromHash,
  openAllLessons,
  toggleLesson,
} from "@/guide/lessonCollapse";
import { HARDWARE_LESSONS, HW_SECTIONS, lessonsFor } from "@/guide/lessons.hardware";

describe("lesson collapse state", () => {
  it("opens a closed lesson and closes an open one", () => {
    const closed = collapseAllLessons();
    const opened = toggleLesson(closed, "mute");
    expect(opened.has("mute")).toBe(true);
    expect(toggleLesson(opened, "mute").has("mute")).toBe(false);
  });

  it("leaves every other lesson untouched while toggling one", () => {
    const cur = new Set(["mute", "solo"]);
    const next = toggleLesson(cur, "loop");
    expect([...next].sort()).toEqual(["loop", "mute", "solo"]);
    expect([...cur].sort()).toEqual(["mute", "solo"]);
  });

  it("expand all opens exactly the lessons that exist, collapse all opens none", () => {
    const ids = HARDWARE_LESSONS.map((l) => l.id);
    expect(openAllLessons(ids).size).toBe(ids.length);
    expect(collapseAllLessons().size).toBe(0);
  });

  it("a lesson anchor names its lesson and nothing else does", () => {
    expect(lessonIdFromHash("#hw-mute", "hw-")).toBe("mute");
    expect(lessonIdFromHash("hw-mute", "hw-")).toBe("mute");
    expect(lessonIdFromHash("#sec-mixing", "hw-")).toBeNull();
    expect(lessonIdFromHash("#", "hw-")).toBeNull();
    expect(lessonIdFromHash("#hw-", "hw-")).toBeNull();
    expect(lessonIdFromHash("", "hw-")).toBeNull();
  });

  it("every hardware lesson is reachable through its own anchor id", () => {
    for (const s of HW_SECTIONS) {
      for (const l of lessonsFor(s.id)) {
        expect(lessonIdFromHash(`#hw-${l.id}`, "hw-")).toBe(l.id);
      }
    }
  });
});
