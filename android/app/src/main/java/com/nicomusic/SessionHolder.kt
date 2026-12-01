package com.nicomusic

/**
 * App-wide handle on the playback session so the activity and the foreground
 * service share one player instead of each creating their own.
 */
object SessionHolder {
    var instance: Session? = null
    var service: PlaybackService? = null
}
