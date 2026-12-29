#pragma once

union SDL_Event;

namespace host
{

class IEventListener
{
public:
    virtual ~IEventListener() = default;

    virtual void OnEvent(const SDL_Event& event) = 0;
};

void SetHostInputListener(IEventListener* listener) noexcept;
void RemoveHostInputListener(const IEventListener* listener) noexcept;

}
