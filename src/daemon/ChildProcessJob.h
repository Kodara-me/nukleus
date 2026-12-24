#pragma once

namespace nukleus
{
// On Windows, puts this process and every process it starts in a job object that ends with it, however it ends.
// Linux needs nothing: each tool asks the kernel for a signal at its parent's death.
bool endChildrenWithThisProcess();
} // namespace nukleus
