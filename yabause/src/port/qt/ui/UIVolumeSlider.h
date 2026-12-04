#ifndef UIVOLUMESLIDER_H
#define UIVOLUMESLIDER_H

#include <QSlider>
#include <QPainter>
#include <QMouseEvent>
#include <QWheelEvent>

/* Volume slider of the toolbar popup: flat track, orange above 100 %
 * (amplification), mark at 100 %, click anywhere to jump there. The arrow
 * keys (QAbstractSlider) and the mouse wheel move it by 1. No Q_OBJECT: it
 * only overrides painting and the mouse. */
class UIVolumeSlider : public QSlider
{
public:
	explicit UIVolumeSlider( QWidget* parent = nullptr ) : QSlider( Qt::Horizontal, parent ) {}

	void setMutedLook( bool muted ) { mMuted = muted; update(); }

	QSize sizeHint() const override { return QSize( 220, 26 ); }

protected:
	void paintEvent( QPaintEvent* ) override
	{
		QPainter p( this );
		p.setRenderHint( QPainter::Antialiasing );
		p.setPen( Qt::NoPen );

		const qreal cy = height() / 2.0;
		const qreal x0 = Radius;
		const qreal x1 = width() - Radius;
		const qreal xv = position( value() );
		const qreal x100 = position( 100 );
		const QColor accent = mMuted ? QColor( 0x6b, 0x70, 0x7d ) : QColor( 0x4c, 0x9a, 0xff );
		const QColor boost = mMuted ? accent : QColor( 0xff, 0xa5, 0x3d );

		p.setBrush( QColor( 0x3a, 0x3f, 0x4b ) );
		p.drawRoundedRect( QRectF( x0, cy - 3, x1 - x0, 6 ), 3, 3 );
		p.setBrush( accent );
		p.drawRoundedRect( QRectF( x0, cy - 3, qMin( xv, x100 ) - x0, 6 ), 3, 3 );
		if ( value() > 100 && maximum() > 100 )
		{
			p.setBrush( boost );
			p.drawRect( QRectF( x100, cy - 3, xv - x100, 6 ) );
		}
		if ( maximum() > 100 )
		{
			p.setBrush( QColor( 0xc8, 0xcc, 0xd6 ) );
			p.drawRect( QRectF( x100 - 0.5, cy - 7, 1, 14 ) );
		}

		const QColor ring = value() > 100 ? boost : accent;
		if ( hasFocus() )
		{
			QColor halo = ring;
			halo.setAlpha( 70 );
			p.setBrush( halo );
			p.drawEllipse( QPointF( xv, cy ), Radius + 1.0, Radius + 1.0 );
		}
		p.setBrush( ring );
		p.drawEllipse( QPointF( xv, cy ), Radius - 2.0, Radius - 2.0 );
		p.setBrush( Qt::white );
		p.drawEllipse( QPointF( xv, cy ), Radius - 5.0, Radius - 5.0 );
	}

	void mousePressEvent( QMouseEvent* e ) override
	{
		if ( e->button() != Qt::LeftButton )
			return;
		setSliderDown( true );
		setValue( valueAt( e->pos().x() ) );
		e->accept();
	}

	void mouseMoveEvent( QMouseEvent* e ) override
	{
		if ( isSliderDown() )
			setValue( valueAt( e->pos().x() ) );
		e->accept();
	}

	void mouseReleaseEvent( QMouseEvent* e ) override
	{
		if ( e->button() == Qt::LeftButton )
			setSliderDown( false );
		e->accept();
	}

	/* One notch = 1 (QSlider would move by several steps). Touch pads send
	   fractions of a notch: they are added up. */
	void wheelEvent( QWheelEvent* e ) override
	{
		const QPoint d = e->angleDelta();
		mWheel += d.y() != 0 ? d.y() : d.x();
		const int steps = mWheel / 120;
		mWheel -= steps * 120;
		if ( steps != 0 )
			setValue( value() + steps );
		e->accept();
	}

private:
	static const int Radius = 10;

	qreal position( int v ) const
	{
		const int range = qMax( 1, maximum() - minimum() );
		return Radius + ( width() - 2.0 * Radius ) * ( v - minimum() ) / range;
	}

	int valueAt( int x ) const
	{
		const qreal span = qMax( 1.0, width() - 2.0 * Radius );
		const qreal v = minimum() + ( x - Radius ) * ( maximum() - minimum() ) / span;
		return qBound( minimum(), qRound( v ), maximum() );
	}

	bool mMuted = false;
	int mWheel = 0;
};

#endif // UIVOLUMESLIDER_H
