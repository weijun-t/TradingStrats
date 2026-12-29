#pragma once

enum class Side { Buy, Sell };

// What every broker must be able to do. The backtester uses SimBroker; the paper
// trader will use TigerPaperBroker. Strategy never talks to a broker directly:
// whoever drives the strategy reads position() and calls placeOrder().
//
// Quantities are doubles only so that SimBroker can allow fractional shares in
// research runs. A real broker always returns whole numbers.
class Broker {
public:
    virtual ~Broker() = default;

    // Shares currently held.
    virtual double position() const = 0;

    // Ask for a market order. (SimBroker fills it at the NEXT open; a real broker
    // sends it to the exchange.)
    virtual void placeOrder(Side side, double shares) = 0;
};
