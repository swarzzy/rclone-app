module rclone-app/librclone

go 1.26.0

// Same as rclone's own go.mod.
godebug (
	multipathtcp=0
	x509negativeserial=1
)

require github.com/rclone/rclone v1.76.1
