#pragma once

namespace rsr
{
// Room at the edge of a page that comes and goes without the user, such as the strip of a running job. It changes
// only while no mouse button is in use: a press and its release then meet the same widget at the same place.
class SteadySpace
{
  public:
    // button: one is held, or was let go in this frame (its click is still to be delivered)
    float take(float wanted, bool button)
    {
        if (!button)
            shown = wanted;
        return shown;
    }

  private:
    float shown = 0;
};
void test_steady_space();
}
