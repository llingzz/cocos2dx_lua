/****************************************************************************
 Copyright (c) 2010-2012 cocos2d-x.org
 Copyright (c) 2012 James Chen
 Copyright (c) 2013-2015 zilongshanren
 Copyright (c) 2017-2018 Xiamen Yaji Software Co., Ltd.

 http://www.cocos2d-x.org
 
 Permission is hereby granted, free of charge, to any person obtaining a copy
 of this software and associated documentation files (the "Software"), to deal
 in the Software without restriction, including without limitation the rights
 to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 copies of the Software, and to permit persons to whom the Software is
 furnished to do so, subject to the following conditions:
 
 The above copyright notice and this permission notice shall be included in
 all copies or substantial portions of the Software.
 
 THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 THE SOFTWARE.
 ****************************************************************************/

#include "ui/UIEditBox/UIEditBoxImpl-emscripten.h"

#if (CC_TARGET_PLATFORM == CC_PLATFORM_EMSCRIPTEN)

#include "ui/UIHelper.h"
#include <emscripten/emscripten.h>

NS_CC_BEGIN
namespace ui
{

EditBoxImplEmscripten* _activeEditBox = nullptr;

extern "C" {

EMSCRIPTEN_KEEPALIVE
void editbox_onInput(char* dataPtr, int dataLength)
{
    if (_activeEditBox && _activeEditBox->isEditingMode())
    {
        std::string newText(dataPtr);
        // 直接更新内部文本和 cocos label
        _activeEditBox->onTextChanged(newText);
    }
    free(dataPtr);
}

EMSCRIPTEN_KEEPALIVE
void editbox_onConfirm(char* dataPtr, int dataLength)
{
    if (_activeEditBox)
    {
        std::string finalText(dataPtr);
        _activeEditBox->onEditEnd(finalText, EditBoxDelegate::EditBoxEndAction::RETURN);
    }
    free(dataPtr);
}

EMSCRIPTEN_KEEPALIVE
void editbox_onBlur(char* dataPtr, int dataLength)
{
    if (_activeEditBox)
    {
        std::string finalText(dataPtr);
        _activeEditBox->onEditEnd(finalText, EditBoxDelegate::EditBoxEndAction::UNKNOWN);
    }
    free(dataPtr);
}

} // extern "C"


bool EditBoxImplEmscripten::s_isInitialized = false;
int EditBoxImplEmscripten::s_editboxChildID = 100;

EditBoxImpl* __createSystemEditBox(EditBox* pEditBox)
{
    return new EditBoxImplEmscripten(pEditBox);
}

EditBoxImplEmscripten::EditBoxImplEmscripten(EditBox* pEditText)
    : EditBoxImplCommon(pEditText)
{
    if (!s_isInitialized) {
        lazyInit();
    }
    s_editboxChildID++;
}

EditBoxImplEmscripten::~EditBoxImplEmscripten()
{
    if (_activeEditBox == this) {
        _activeEditBox = nullptr;
    }
}

bool EditBoxImplEmscripten::isEditing()
{
    return _editingMode;
}

void EditBoxImplEmscripten::onTextChanged(const std::string& text)
{
    _text = text;

    // 实时更新 cocos label 显示
    if (_label) {
        if (_editBoxInputFlag == EditBox::InputFlag::PASSWORD) {
            std::string stars(_text.length(), '*');
            _label->setString(stars);
        } else {
            _label->setString(_text);
        }
        _label->setVisible(true);
        _labelPlaceHolder->setVisible(false);
    }

    // 通知 delegate
    editBoxEditingChanged(_text);
}

void EditBoxImplEmscripten::onEditEnd(const std::string& text, EditBoxDelegate::EditBoxEndAction action)
{
    _text = text;
    _activeEditBox = nullptr;

    // 隐藏 HTML input
    EM_ASM({
        var input = Module._editboxInput;
        if (input) {
            input.style.display = 'none';
            input.blur();
        }
    });

    editBoxEditingDidEnd(_text, action);
    onEndEditing(_text);
}

void EditBoxImplEmscripten::createNativeControl(const Rect& frame)
{
    this->createEditCtrl(cocos2d::ui::EditBox::InputMode::ANY);
}

void EditBoxImplEmscripten::setNativeFont(const char* pFontName, int fontSize)
{
    // 字体大小由 cocos label 控制，HTML input 透明不可见，不需要设置
    _label->setSystemFontName(pFontName);
    _label->setSystemFontSize(fontSize);
    refreshInactiveText();
}

void EditBoxImplEmscripten::setNativeFontColor(const Color4B& color)
{
    // 颜色由 cocos label 控制
    _label->setTextColor(color);
    refreshInactiveText();
}

void EditBoxImplEmscripten::setNativePlaceholderFont(const char* pFontName, int fontSize)
{
    // 字体大小由 cocos label 控制，HTML input 透明不可见，不需要设置
    _labelPlaceHolder->setSystemFontName(pFontName);
    _labelPlaceHolder->setSystemFontSize(fontSize);
    refreshInactiveText();
}

void EditBoxImplEmscripten::setNativePlaceholderFontColor(const Color4B& color)
{
    // 颜色由 cocos label 控制
    _labelPlaceHolder->setTextColor(color);
    refreshInactiveText();
}

void EditBoxImplEmscripten::setNativeInputMode(EditBox::InputMode inputMode)
{
    _editBoxInputMode = inputMode;
}

void EditBoxImplEmscripten::setNativeInputFlag(EditBox::InputFlag inputFlag)
{
    _editBoxInputFlag = inputFlag;
}

void EditBoxImplEmscripten::setNativeReturnType(EditBox::KeyboardReturnType returnType)
{
    _keyboardReturnType = returnType;
}

void EditBoxImplEmscripten::setNativeTextHorizontalAlignment(TextHAlignment alignment)
{
    _alignment = alignment;
}

void EditBoxImplEmscripten::setNativeText(const char* pText)
{
    if (pText) {
        _text = pText;
        EM_ASM({
            var input = Module._editboxInput;
            if (input) {
                input.value = UTF8ToString($0);
            }
        }, pText);
    }
}

void EditBoxImplEmscripten::setNativePlaceHolder(const char* pText)
{
}

void EditBoxImplEmscripten::setNativeVisible(bool visible)
{
    EM_ASM({
        var input = Module._editboxInput;
        if (!input) return;

        if ($0 == 0) {
            input.style.display = 'none';
            input.blur();
        } else {
            input.style.display = 'block';
        }
    }, (int)visible);
}

void EditBoxImplEmscripten::updateNativeFrame(const Rect& rect)
{
    // HTML input 覆盖在 canvas 对应区域上（透明），只接收输入
    EM_ASM({
        var input = Module._editboxInput;
        if (!input) return;

        var canvas = document.getElementById('canvas');
        if (!canvas) return;

        var canvasRect = canvas.getBoundingClientRect();
        var scaleX = canvasRect.width / canvas.width;
        var scaleY = canvasRect.height / canvas.height;

        // 将 Cocos 坐标转换为屏幕像素坐标
        input.style.left = (canvasRect.left + $0 * scaleX) + 'px';
        input.style.top = (canvasRect.top + $1 * scaleY) + 'px';
        input.style.width = ($2 * scaleX) + 'px';
        input.style.height = ($3 * scaleY) + 'px';
    }, rect.origin.x, rect.origin.y, rect.size.width, rect.size.height);
}

const char* EditBoxImplEmscripten::getNativeDefaultFontName()
{
    return "serif";
}

void EditBoxImplEmscripten::nativeOpenKeyboard()
{
    _activeEditBox = this;
    this->editBoxEditingDidBegin();

    if (_label) {
        _label->setVisible(!_text.empty());
    }

    EM_ASM({
        var input = Module._editboxInput;
        if (!input) return;

        var inputMode = $1;
        var inputFlag = $2;

        if (inputMode == 2) {
            input.type = 'number';
        } else if (inputMode == 3) {
            input.type = 'tel';
        } else if (inputFlag == 0) {
            input.type = 'password';
        } else {
            input.type = 'text';
        }

        var labelFontSize = $4; // 从 C++ 传入 _label 的字号
        if (labelFontSize > 0) {
            input.style.fontSize = labelFontSize + 'px';
        }

        input.value = UTF8ToString($0);
        input.maxLength = $3 > 0 ? $3 : 524288;
        input.style.display = 'block';
        input.focus({ preventScroll: true });
        if (input.type === 'text' || input.type === 'password' || input.type === 'search' || input.type === 'tel' || input.type === 'url') {
            input.setSelectionRange(input.value.length, input.value.length);
        }
    }, this->getText(), (int)_editBoxInputMode, (int)_editBoxInputFlag, (int)_maxLength,_label ? (int)_label->getSystemFontSize() : 28);

    auto rect = ui::Helper::convertBoundingBoxToScreen(_editBox);
    this->updateNativeFrame(rect);
}

void EditBoxImplEmscripten::nativeCloseKeyboard()
{
    EM_ASM({
        var input = Module._editboxInput;
        if (input) {
            input.style.display = 'none';
            input.blur();
        }
    });
}

void EditBoxImplEmscripten::setNativeMaxLength(int maxLength)
{
}

void EditBoxImplEmscripten::lazyInit()
{
    EM_ASM({
        var input = document.createElement('input');
        Module._editboxInput = input;

        input.setAttribute('tabindex', '-1');
        input.setAttribute('autocapitalize', 'none');
        input.setAttribute('autocomplete', 'off');
        input.setAttribute('autocorrect', 'off');
        input.setAttribute('spellcheck', 'false');

        input.type = 'text';
        input.style.position = 'fixed';
        input.style.left = '0px';
        input.style.top = '0px';
        input.style.width = '100%';
        input.style.height = '100%';
        input.style.display = 'none';
        input.style.zIndex = '999999';
        input.style.opacity = '0.01';
        input.style.background = 'transparent';
        input.style.border = 'none';
        input.style.outline = 'none';
        input.style.color = 'transparent';
        input.style.caretColor = 'transparent';
        input.style.pointerEvents = 'auto';

        input._composing = false;

        var canvas = document.getElementById('canvas');
        var originalCanvasTabIndex = canvas ? canvas.getAttribute('tabindex') : '0';

        input.addEventListener('focus', function(e) {
            var canvas = document.getElementById('canvas');
            if (canvas) {
                canvas.blur();
                canvas.setAttribute('tabindex', '-2');
            }
        });

        input.addEventListener('blur', function() {
            var canvas = document.getElementById('canvas');
            if (canvas) {
                canvas.setAttribute('tabindex', originalCanvasTabIndex);
            }
        });

        document.body.appendChild(input);

        function sendToWasm(funcName) {
            try {
                var value = input.value;
                // 正确处理空字符串：分配至少一个字节的空间
                var len = lengthBytesUTF8(value) + 1;
                var buf = _malloc(len);
                stringToUTF8(value, buf, len);
                Module['_' + funcName](buf, len);
            } catch(e) {
                console.error('[EditBox] sendToWasm error:', e);
            }
        }

        // 捕获阶段阻止键盘事件传播至 Cocos 引擎
        input.addEventListener('keydown', function(e) {
            e.stopImmediatePropagation();

            // 处理 Enter 键确认
            if (e.key === 'Enter') {
                e.preventDefault();
                sendToWasm('editbox_onConfirm');
                return;
            }

            if (e.key === 'Backspace') {
                // 获取当前值和光标/选区信息
                var oldValue = input.value;
                var start = input.selectionStart;
                var end = input.selectionEnd;

                // 如果只按退格且光标在开头且无选中，无变化
                if (start === end && start === 0) {
                    return;
                }

                // 使用 setTimeout 确保在浏览器默认行为（如果有）之后执行
                setTimeout(function() {
                    // 如果值未改变（被引擎 preventDefault 阻止），手动删除
                    if (input.value === oldValue) {
                        var newValue;
                        if (start !== end) {
                            // 有选中区域：直接删除选中部分
                            newValue = oldValue.substring(0, start) + oldValue.substring(end);
                        } else {
                            newValue = oldValue.substring(0, start - 1) + oldValue.substring(start);
                        }

                        input.value = newValue;

                        // 设置新光标位置
                        var newPos = (start !== end) ? start : start - 1;
                        if (input.type === 'text' || input.type === 'password' || input.type === 'search' || input.type === 'tel' || input.type === 'url') {
                            input.setSelectionRange(input.value.length, input.value.length);
                        }

                        // 手动触发 input 事件以便更新 UI
                        var inputEvent = new Event('input', { bubbles: true });
                        input.dispatchEvent(inputEvent);

                        // 发送到 C++
                        if (!input._composing) {
                            sendToWasm('editbox_onInput');
                        }
                    } else {
                        // 浏览器已执行删除，但可能未触发 input 事件？再同步一次保险
                        if (!input._composing) {
                            sendToWasm('editbox_onInput');
                        }
                    }
                }, 0);
            }
        }, true);

        input.addEventListener('keypress', function(e) {
            e.stopImmediatePropagation();
        }, true);

        input.addEventListener('keyup', function(e) {
            e.stopImmediatePropagation();
        }, true);

        // 输入事件：实时更新（英文、数字、粘贴等）
        input.addEventListener('input', function(e) {
            if (input._composing) return;
            sendToWasm('editbox_onInput');
        });

        input.addEventListener('compositionstart', function(e) {
            input._composing = true;
        });

        input.addEventListener('compositionend', function(e) {
            input._composing = false;
            sendToWasm('editbox_onInput');
        });

        input.addEventListener('blur', function() {
            setTimeout(function() {
                if (document.activeElement === input) return;
                sendToWasm('editbox_onBlur');
            }, 50);
        });
    });

    s_isInitialized = true;
}

void EditBoxImplEmscripten::createEditCtrl(EditBox::InputMode inputMode)
{
    // input 元素在 lazyInit 中已创建，这里无需额外操作
}

} // end of ui namespace

NS_CC_END

#endif /* #if (CC_TARGET_PLATFORM == CC_PLATFORM_EMSCRIPTEN) */