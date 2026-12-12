#pragma once

#include <QtWidgets/QDoubleSpinBox>

#include <limits>

// The oversized-player percentage is the one camera control whose value is
// not whole in its stored domain, so its field carries max_digits10 decimals.
// Printed as fixed point that is "100.00000000000000000%", which overruns the
// field in both the main window and the Camera Experiments dialog and takes
// the suffix with it. Both surfaces use this, so the unit stays visible and
// the two read the same.
class CameraPercentSpinBox : public QDoubleSpinBox {
 public:
  using QDoubleSpinBox::QDoubleSpinBox;

 protected:
  QString textFromValue(double value) const override {
    return locale().toString(value, 'g', std::numeric_limits<double>::max_digits10);
  }
};
