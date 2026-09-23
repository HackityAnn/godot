extends Control


# Button handler
var _button_pressed := false


func _ready():
	# Connect button
	$VBoxLayout/HBoxButtons/Button.toggled.connect(_on_button_toggled)
	# Connect line edit
	$VBoxLayout/HBoxInput/LineEdit.text_changed.connect(_on_text_changed)
	# Connect checkbox
	$VBoxLayout/HBoxToggle/CheckBox.toggled.connect(_on_toggle_toggled)
	# Connect dialog button
	$VBoxLayout/HBoxDialog/DialogButton.pressed.connect(_on_dialog_button_pressed)
	# Connect dialog close button
	$VBoxLayout/AcceptDialog/DialogBody/DialogCloseButton.pressed.connect(_on_dialog_close_pressed)
	$VBoxLayout/ScrollContainer.get_v_scroll_bar().value_changed.connect(_on_scroll_changed)


func _on_button_toggled(p_pressed: bool) -> void:
	_button_pressed = p_pressed
	var state := "pressed" if p_pressed else "not pressed"
	$VBoxLayout/HBoxButtons/ButtonState.text = "State: %s" % state


func _on_text_changed(p_new_text: String) -> void:
	if p_new_text.is_empty():
		$VBoxLayout/HBoxInput/InputState.text = "Input: (empty)"
	else:
		$VBoxLayout/HBoxInput/InputState.text = "Input: %s" % p_new_text


func _on_toggle_toggled(p_pressed: bool) -> void:
	var state := "checked" if p_pressed else "unchecked"
	$VBoxLayout/HBoxToggle/ToggleState.text = "State: %s" % state


func _on_scroll_changed(p_value: float) -> void:
	var state := "at top" if is_zero_approx(p_value) else "moved"
	$VBoxLayout/ScrollState.text = "Scroll: %s" % state


func _on_dialog_button_pressed() -> void:
	$VBoxLayout/AcceptDialog.popup_centered()
	$VBoxLayout/HBoxDialog/DialogState.text = "Dialog: open"


func _on_dialog_close_pressed() -> void:
	$VBoxLayout/AcceptDialog.hide()
	$VBoxLayout/HBoxDialog/DialogState.text = "Dialog: closed"
