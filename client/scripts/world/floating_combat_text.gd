class_name FloatingCombatText
extends Node3D

## Billboarded 3D floating combat text that rises and fades out over its lifetime.

var _label: Label3D
var _elapsed: float = 0.0
var _duration: float = 1.15
var _rise_speed: float = 1.55
var _base_color: Color = Color.WHITE


func setup(text: String, color: Color, spawn_pos: Vector3, font_size: int = 40, duration: float = 1.15) -> void:
	position = spawn_pos + Vector3(randf_range(-0.35, 0.35), 0.0, randf_range(-0.25, 0.25))
	_base_color = color
	_duration = duration

	_label = Label3D.new()
	_label.text = text
	_label.billboard = BaseMaterial3D.BILLBOARD_ENABLED
	_label.no_depth_test = true
	_label.font_size = font_size
	_label.outline_size = 10
	_label.modulate = _base_color
	_label.outline_modulate = Color(0.05, 0.05, 0.08, 1.0)
	add_child(_label)


func _process(delta: float) -> void:
	_elapsed += delta
	if _elapsed >= _duration:
		queue_free()
		return
	var t: float = _elapsed / _duration
	position.y += _rise_speed * (1.0 - t * 0.45) * delta
	if _label != null:
		var alpha: float = 1.0 if t < 0.55 else clampf(1.0 - (t - 0.55) / 0.45, 0.0, 1.0)
		_label.modulate = Color(_base_color.r, _base_color.g, _base_color.b, alpha)
		_label.outline_modulate = Color(0.05, 0.05, 0.08, alpha)
