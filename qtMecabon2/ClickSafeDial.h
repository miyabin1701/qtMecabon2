// ClickSafeDial.h
#pragma once

#include <QDial>
#include <QMouseEvent>
#include <QTimer>

#if 1
// ClickSafeDial.h
#pragma once

#include <QDial>
#include <QMouseEvent>
#include <QTimer>

class ClickSafeDial : public QDial {
    Q_OBJECT

public:
    using QDial::QDial;

protected:
    bool event(QEvent* event) override {
        if (event->type() == QEvent::MouseButtonPress) {
            startValue = value();  // 値を保存（mousePressEventの前）
            dragging = false;
        } else if (event->type() == QEvent::MouseMove) {
            dragging = true;
        }
        return QDial::event(event);  // 通常処理へ渡す
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        const int currentValue = value();
        const int delta = std::abs(currentValue - startValue);
        constexpr int jumpThreshold = 50;

        qDebug() << "[ClickSafeDial] mouseReleaseEvent before:" << currentValue;

        QDial::mouseReleaseEvent(event);  // 先に実行（重要）

        qDebug() << "[ClickSafeDial] mouseReleaseEvent after:" << value();

        if (!dragging && delta > jumpThreshold) {
            // クリック & ジャンプ大 → 戻す
            qDebug() << "[ClickSafeDial] click jump too big, revert:" << startValue << "(delta:" << delta << ")";
            QTimer::singleShot(0, this, [this]() {
                QSignalBlocker blocker(this);  // valueChanged抑制
                setValue(startValue);         // 値を元に戻す
                update();                     // 再描画
            });
        } else {
            qDebug() << "[ClickSafeDial] accepted:" << value() << "(delta:" << delta << ")";
        }
    }

    void paintEvent(QPaintEvent* e) override {
        qDebug() << "[paint] actual value:" << value();
        QDial::paintEvent(e);
    }

private:
    bool dragging = false;
    int startValue = 0;
};

#else
class ClickSafeDial : public QDial {
    Q_OBJECT

public:
    using QDial::QDial;

protected:
    bool event(QEvent* event) override {
        if (event->type() == QEvent::MouseButtonPress) {
            startValue = value();  // 値を保存（mousePressEventの前）
            dragging = false;
        } else if (event->type() == QEvent::MouseMove) {
            dragging = true;
        }
        return QDial::event(event);  // 通常処理へ渡す
    }

protected:
    void mouseReleaseEvent(QMouseEvent* event) override {
		qDebug() << "[ClickSafeDial] mouseReleaseEvent before:" << value();
        QDial::mouseReleaseEvent(event);  // 先に実行（重要）
		qDebug() << "[ClickSafeDial] mouseReleaseEvent after:" << value();

        if (!dragging) {
            QTimer::singleShot(0, this, [this]() {
                QSignalBlocker blocker(this);  // valueChanged抑制
                setValue(startValue);         // 値を元に戻す
            });
        }
    }
	void paintEvent(QPaintEvent* e) override
	{
		qDebug() << "[paint] actual value:" << value();
		QDial::paintEvent(e);
	}

private:
    bool dragging = false;
    int startValue = 0;
};
#endif
